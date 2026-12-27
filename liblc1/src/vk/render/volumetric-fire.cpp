#include "lc1/vk/render/volumetric-fire.hpp"

#include "lc1/scene/camera.hpp"
#include "lc1/scene/scene.hpp"
#include "lc1/vk/render/frame-resources.hpp"
#include "lc1/vk/render/graphics-state.hpp"
#include "lc1/vk/resources/command-buffer.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <limits>

namespace lc1 {
namespace {
// fire-common.slang: one cell holds velocity and heat. Jacobi iterations
// reuse the same pair of scalar grids.
constexpr glm::uvec3 grid{64, 88, 56};
constexpr auto cells = grid.x * grid.y * grid.z;
constexpr float spacing = .018F;
constexpr double hz = 60;
constexpr std::uint32_t spark_count = 256;
constexpr auto storage =
    vk::BufferUsageFlagBits2::eShaderDeviceAddress | vk::BufferUsageFlagBits2::eTransferDst;

struct FireView {
    glm::vec4 eye_time, forward_step, right, up;
    glm::vec4 rect;
    glm::vec4 projection; // Depth coefficients and target extent.
    vk::DeviceAddress flow{}, sparks{};
    HeapIndex depth{};
    float phase, base, strength;
};

static_assert(sizeof(FireView) == 128);
static_assert(sizeof(scene::FireLog) == 32 && offsetof(scene::FireLog, axis) == 16);
} // namespace

VolumetricFire::Field::Field(Device const &device)
    : solver(ShaderObject::load_from_file(device, "shaders/fire-flow.spv", "simulate",
                                          vk::ShaderStageFlagBits::eCompute, {})),
      shaders(device, "shaders/fire.spv"), flow(device, cells * sizeof(glm::vec4), storage),
      temporary(device, flow.size(), storage), pressure(device, 2 * cells * sizeof(float), storage),
      divergence(device, cells * sizeof(float), storage),
      sparks(device, spark_count * 2 * sizeof(glm::vec4), storage),
      logs(device, sizeof(scene::fire_logs), vk::BufferUsageFlagBits2::eShaderDeviceAddress,
           vma::AllocationCreateFlagBits::eHostAccessSequentialWrite)
{
    logs.upload(std::as_bytes(std::span{scene::fire_logs}));
}

void VolumetricFire::Field::advance(CommandBuffer &cmd, double seconds)
{
    // Do not replay time spent outside the frustum or a backlog at high game speeds.
    bool const initial = !previous || seconds < *previous;
    fraction = initial ? 1. : fraction + std::min(3., (seconds - *previous) * hz);
    previous = seconds;
    int const steps = int(std::floor(fraction + 1e-8));
    fraction -= steps;
    if (!steps)
        return;

    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    auto barrier = [&](vk::PipelineStageFlags2 src, vk::AccessFlags2 writes,
                       vk::PipelineStageFlags2 dst, vk::AccessFlags2 access) {
        vk::MemoryBarrier2 memory{.srcStageMask = src,
                                  .srcAccessMask = writes,
                                  .dstStageMask = dst,
                                  .dstAccessMask = access};
        cmd.raii().pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(memory));
    };
    constexpr auto compute = Stage::eComputeShader;
    constexpr auto consumers = Stage::eFragmentShader | Stage::eVertexShader;
    constexpr auto read_write = Access::eShaderStorageRead | Access::eShaderStorageWrite;
    // The previous slot may still be marching or drawing its sparks.
    barrier(consumers | compute, Access::eShaderStorageWrite, initial ? Stage::eTransfer : compute,
            initial ? vk::AccessFlags2{Access::eTransferWrite} : read_write);
    if (initial) {
        tick = 0;
        for (auto buffer : {&flow, &pressure, &divergence, &sparks})
            cmd.raii().fillBuffer(*buffer->raii(), 0, buffer->size(), 0);
        barrier(Stage::eTransfer, Access::eTransferWrite, compute, read_write);
    }

    struct FlowInputs {
        vk::DeviceAddress flow, temporary, pressure, divergence, sparks;
        float time{}, dt, wind{};
        int mode{};
        std::uint32_t tick{};
        float wind_z{};
        vk::DeviceAddress logs;
    };

    static_assert(sizeof(FlowInputs) == 72 && offsetof(FlowInputs, logs) == 64);
    FlowInputs data{.flow = flow.device_address(),
                    .temporary = temporary.device_address(),
                    .pressure = pressure.device_address(),
                    .divergence = divergence.device_address(),
                    .sparks = sparks.device_address(),
                    .dt = 1.F / hz,
                    .logs = logs.device_address()};
    cmd.bind_shaders(std::array{vk::ShaderStageFlagBits::eCompute}, std::array{*solver.raii()});
    for (int step = 0; step < steps; ++step) {
        data.tick = ++tick;
        data.time = tick * data.dt;
        float const gust = glm::smoothstep(.92F, 1.F, std::sin(data.time * .93F));
        data.wind = .06F + .1F * std::sin(data.time * 3) + .47F * gust;
        data.wind_z = .12F * std::sin(data.time * 1.31F);
        // Advection, divergence, six Jacobi sweeps, projection, then sparks.
        for (int mode : {0, 1, 2, 3, 2, 3, 2, 3, 4, 5}) {
            data.mode = mode;
            cmd.push_data(std::span{&data, 1});
            if (mode == 5)
                cmd.raii().dispatch(1, 1, 1);
            else
                cmd.raii().dispatch(grid.x / 8, grid.y / 4, grid.z / 4);
            barrier(compute, Access::eShaderStorageWrite, compute, read_write);
        }
    }
    barrier(compute, Access::eShaderStorageWrite, consumers, Access::eShaderStorageRead);
}

bool VolumetricFire::add_passes(RenderGraph &graph, Device const &device, FrameResources &resources,
                                vk::Extent2D render_extent,
                                RenderGraph::SampledAttachment const &background,
                                scene::FpsCamera const &camera, scene::Scene const &input)
{
    auto const fires = input.fires();
    if (fires.empty())
        return false;
    auto const projection = camera.projection_matrix();
    auto const extent = glm::vec3(grid) * spacing;
    glm::vec2 const pixels_per_ndc{.5F * render_extent.width, .5F * render_extent.height};
    float const near_plane = projection[3][2] / projection[2][2];

    struct Draw {
        FireView view;
        float depth;
        std::uint32_t instances;
    };

    std::vector<Draw> draws;
    auto const forward = camera.forward();
    auto const right = camera.right();
    auto const up = camera.up();
    for (auto const &fire : fires) {
        // The logs occupy the bottom of the shared field. Start torches at
        // the hot plume above them, and let furnaces use the wider lower layer.
        bool const torch =
            fire.kind == scene::FireKind::Torch || fire.kind == scene::FireKind::WallTorch;
        float const base = torch ? .26F : fire.kind == scene::FireKind::Furnace ? .12F : 0.F;
        auto const anchor = fire.position - camera.position();
        // A torch has a round head. A stable azimuth per bearer/mount prevents
        // adjacent flames from leaning and shedding embers in lockstep.
        auto const yaw = torch ? fire.phase * glm::two_pi<float>() : fire.yaw;
        auto world = glm::mat3{glm::rotate(glm::mat4{1}, yaw, glm::vec3{0, 1, 0})};
        world[0] *= fire.scale.x;
        world[1] = {fire.trail.x, fire.scale.y, fire.trail.y};
        world[2] *= fire.scale.z;
        float nearest = std::numeric_limits<float>::max();
        glm::vec2 low{1}, high{-1};
        float farthest = 0;
        for (int corner = 0; corner < 8; ++corner) {
            glm::vec3 const local{(corner & 1 ? .5F : -.5F) * extent.x,
                                  corner & 2 ? extent.y - base : 0.F,
                                  (corner & 4 ? .5F : -.5F) * extent.z};
            auto const offset = anchor + world * local;
            float const depth = glm::dot(forward, offset);
            farthest = std::max(farthest, depth);
            nearest = std::min(nearest, depth);
            auto const ndc = glm::vec2{glm::dot(right, offset) * projection[0][0],
                                       glm::dot(up, offset) * projection[1][1]} /
                             std::max(near_plane, depth);
            low = glm::min(low, ndc);
            high = glm::max(high, ndc);
        }
        if (farthest <= near_plane || nearest * (projection[2][2] + 1) <= projection[3][2] ||
            low.x >= high.x || low.y >= high.y)
            continue;
        // A distant hearth alone must not wake the shared solver for a subpixel volume.
        auto const pixels = (high - low) * pixels_per_ndc;
        if (pixels.x < 1 && pixels.y < 1)
            continue;

        float const distance = glm::length(anchor);
        float strength = fire.strength;
        if (auto const &fog = input.fog())
            strength *= 1.F - glm::smoothstep(fog->start, fog->end, distance);
        if (strength <= 0)
            continue;
        // Transform rays (including the trail shear) once per source. The
        // unnormalised local basis preserves the axial distance from scene.depth.
        auto const local = glm::inverse(world);
        auto const eye = glm::vec3{0, base, 0} - local * anchor;
        float const footprint = distance / fire.scale.y;
        float const step = std::clamp(footprint * .002F,
                                      fire.kind == scene::FireKind::Furnace ? .016F : .011F, .04F);
        float const phase =
            !torch ? glm::fract(glm::dot(fire.position, glm::vec3{.335F, .192F, .578F}))
                   : fire.phase;
        std::uint32_t const sparks = footprint > 42.F ? 0 : torch ? 48 : spark_count;
        draws.push_back({.view = {.eye_time = {eye, 0},
                                  .forward_step = {local * forward, step},
                                  .right = {local * right, 1 / projection[0][0]},
                                  .up = {local * up, 1 / projection[1][1]},
                                  .rect = {low, high},
                                  .projection = {projection[2][2], projection[3][2], 0, 0},
                                  .phase = phase,
                                  .base = base,
                                  .strength = strength},
                         .depth = glm::dot(anchor, forward),
                         .instances = 1 + sparks});
    }
    if (draws.empty())
        return false;
    std::ranges::sort(draws, std::greater{}, &Draw::depth);
    if (!field_)
        field_.emplace(device);
    graph.add_pass("Fire flow", {"frame.inputs"}, {"fire.flow"},
                   [this, &resources, seconds = input.fire_seconds()](CommandBuffer &cmd) {
                       cmd.bind_descriptor_heap(*resources.descriptor_heap);
                       field_->advance(cmd, seconds);
                   });
    graph.add_in_place_pass(
        "Fire volume", {background.name, "scene.depth", "fire.flow"}, background.name, "hdr.fire",
        [this, &resources, target = background.image,
         draws = std::move(draws)](CommandBuffer &cmd) mutable {
            auto const &hdr = *target.get();
            auto const extent = hdr.extent();
            auto const &commands = cmd.raii();
            using Stage = vk::PipelineStageFlagBits2;
            using Access = vk::AccessFlagBits2;
            using Layout = vk::ImageLayout;
            constexpr auto output = Stage::eColorAttachmentOutput;
            constexpr auto samples = Stage::eFragmentShader | Stage::eComputeShader;
            hdr.transition_layout(
                commands, Layout::eShaderReadOnlyOptimal, Layout::eColorAttachmentOptimal,
                samples | output, Access::eShaderSampledRead | Access::eColorAttachmentWrite,
                output, Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
            vk::RenderingAttachmentInfo color{.imageView = *hdr.view(),
                                              .imageLayout = Layout::eColorAttachmentOptimal,
                                              .loadOp = vk::AttachmentLoadOp::eLoad,
                                              .storeOp = vk::AttachmentStoreOp::eStore};
            vk::RenderingInfo rendering{.renderArea = {{0, 0}, extent}, .layerCount = 1};
            commands.beginRendering(rendering.setColorAttachments(color));
            cmd.bind_descriptor_heap(*resources.descriptor_heap);
            field_->shaders.bind_to_command_buffer(cmd);
            set_graphics_state(commands, {.depth_write = false, .blend = true});
            float const height = static_cast<float>(extent.height);
            commands.setViewportWithCount(vk::Viewport{.y = height,
                                                       .width = static_cast<float>(extent.width),
                                                       .height = -height,
                                                       .maxDepth = 1});
            commands.setScissorWithCount(vk::Rect2D{{0, 0}, extent});
            for (auto &draw : draws) {
                auto &view = draw.view;
                view.flow = field_->flow.device_address();
                view.sparks = field_->sparks.device_address();
                view.depth = *resources.depth_index;
                view.eye_time.w = static_cast<float>(field_->tick / hz);
                view.projection.z = extent.width;
                view.projection.w = extent.height;
                cmd.push_data(std::span{&view, 1});
                commands.draw(6, draw.instances, 0, 0);
            }
            commands.endRendering();
            hdr.transition_layout(
                commands, Layout::eColorAttachmentOptimal, Layout::eShaderReadOnlyOptimal, output,
                Access::eColorAttachmentWrite, samples, Access::eShaderSampledRead);
        });
    return true;
}
} // namespace lc1
