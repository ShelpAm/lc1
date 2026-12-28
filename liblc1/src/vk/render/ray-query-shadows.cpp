#include "lc1/vk/render/ray-query-shadows.hpp"
#include "lc1/vk/render/graphics-state.hpp"

#include "frame-scene.hpp"
#include "lc1/scene/camera.hpp"
#include "lc1/vk/core/device.hpp"
#include "lc1/vk/render/frame-resources.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/resources/command-buffer.hpp"

#include <algorithm>
#include <array>

namespace lc1 {
namespace {

// Matches the push constant block in visibility.slang.
struct VisibilityPushData {
    HeapIndex camera;
    HeapIndex object;
    std::uint32_t surface_id;
    std::uint32_t moving;
};

struct ShadowTraceData {
    HeapIndex surface;
    HeapIndex receivers;
    HeapIndex lights;
    HeapIndex temporal;
    vk::DeviceAddress scene;
};

static_assert(sizeof(VisibilityPushData) == 16);
static_assert(sizeof(ShadowTraceData) == 24 && offsetof(ShadowTraceData, scene) == 16);

ShaderObject make_shadow_trace_shader(Device const &device)
{
    auto const required = vk::FormatFeatureFlagBits::eColorAttachment |
                          vk::FormatFeatureFlagBits::eSampledImage |
                          vk::FormatFeatureFlagBits::eStorageImage;
    if ((device.raii_physical()
             .getFormatProperties(vk::Format::eR32G32B32A32Uint)
             .optimalTilingFeatures &
         required) != required)
        throw Error("RGBA32Uint shadow visibility attachments are unsupported");
    return ShaderObject::load_from_file(device, "shaders/shadow-trace.spv", "traceMain",
                                        vk::ShaderStageFlagBits::eCompute, {});
}

GraphicsShaders make_shadow_temporal_shaders(Device const &device)
{
    auto const required =
        vk::FormatFeatureFlagBits::eColorAttachment | vk::FormatFeatureFlagBits::eSampledImage;
    if ((device.raii_physical()
             .getFormatProperties(vk::Format::eR32G32B32A32Sfloat)
             .optimalTilingFeatures &
         required) != required)
        throw Error("RGBA32Sfloat shadow surface attachments are unsupported");
    return {device, "shaders/temporal-shadows.spv", "temporalVert", "temporalFrag"};
}

} // namespace

RayQueryShadows::RayQueryShadows(Device const &device, vk::Format depth_format)
    : device_{&device}, depth_format_{depth_format},
      trace_shader_{make_shadow_trace_shader(device)},
      surface_shaders_{device, "shaders/visibility.spv", "vertMain", "surfaceMain"},
      temporal_shaders_{make_shadow_temporal_shaders(device)},
      spatial_shaders_{device, "shaders/spatial-shadows.spv", "spatialVert", "spatialFrag"}
{
}

void RayQueryShadows::reset_history() noexcept
{
    history_valid_ = false;
    sequence_ = 0;
    previous_draws_.clear();
    previous_lights_.clear();
}

void RayQueryShadows::add_passes(RenderGraph &graph, FrameResources &resources, vk::Extent2D extent,
                                 std::shared_ptr<FrameScene const> scene)
{
    if (!scene->graphics.shadows) {
        graph.add_pass("Invalidate shadow history", {}, {},
                       [this](CommandBuffer &) { reset_history(); });
        if (!scene->diffuse_gi)
            return;
        graph.add_pass("Surface preparation", {"frame.inputs"}, {"surface.frame"},
                       [this, &resources, extent](CommandBuffer &) {
                           ensure_attachments(resources, extent);
                           resources.pass_data.current_surface = resources.image_index(
                               resources.surface_index, *resources.attachments->scene_surface);
                       });
        graph.add_attachment_pass(
            "Scene surface", {"frame.uniforms", "geometry.ready", "surface.frame"},
            {{"scene.surface", resources.attachments->scene_surface}},
            [this, &resources, extent, scene](CommandBuffer &cmd,
                                              std::span<vk::AttachmentStoreOp const> stores) {
                cmd.bind_descriptor_heap(*resources.descriptor_heap);
                record_surface(cmd, resources, extent, scene->draws,
                               vk::AttachmentStoreOp::eDontCare, stores[0]);
            });
        return;
    }
    graph.add_pass("Shadow frame preparation", {"frame.inputs"}, {"shadow.frame", "shadow.history"},
                   [this, &resources, extent, scene](CommandBuffer &cmd) {
                       prepare_frame(cmd, resources, extent, scene->shadow_lights(), scene->draws);
                   });
    graph.add_attachment_pass(
        "Shadow receivers", {"frame.uniforms", "geometry.ready", "shadow.frame"},
        {{"shadow.receivers", resources.attachments->shadow_visibility},
         {"scene.surface", resources.attachments->scene_surface}},
        [this, &resources, extent, scene](CommandBuffer &cmd,
                                          std::span<vk::AttachmentStoreOp const> stores) {
            cmd.bind_descriptor_heap(*resources.descriptor_heap);
            record_surface(cmd, resources, extent, scene->draws, stores[0], stores[1]);
        });
    std::vector<std::string> inputs{"shadow.receivers", "scene.surface", "frame.uniforms",
                                    "ray.scene", "shadow.frame"};
    if (scene->lights.size() > cluster_threshold)
        inputs.emplace_back("light.clusters");
    graph.add_in_place_pass(
        "Shadow visibility", std::move(inputs), "shadow.receivers", "shadow.raw_visibility",
        [this, &resources, extent](CommandBuffer &cmd) {
            auto const &image = *resources.attachments->shadow_visibility;
            auto &slot = resources.shadow_storage_index;
            if (slot)
                resources.descriptor_heap->write_image(*slot, image, vk::ImageLayout::eGeneral,
                                                       vk::DescriptorType::eStorageImage);
            else
                slot = resources.descriptor_heap->allocate_image(image, vk::ImageLayout::eGeneral,
                                                                 vk::DescriptorType::eStorageImage);
            image.transition_layout(
                cmd.raii(), vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eGeneral,
                vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite,
                vk::PipelineStageFlagBits2::eComputeShader,
                vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
            cmd.bind_descriptor_heap(*resources.descriptor_heap);
            cmd.bind_shaders(std::array{vk::ShaderStageFlagBits::eCompute},
                             std::array{*trace_shader_.raii()});
            ShadowTraceData const data{resources.pass_data.current_surface, *slot,
                                       resources.lights_index, resources.pass_data.temporal,
                                       resources.ray_scene.address()};
            cmd.push_data(std::span{&data, 1});
            cmd.raii().dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
            image.transition_layout(cmd.raii(), vk::ImageLayout::eGeneral,
                                    vk::ImageLayout::eShaderReadOnlyOptimal,
                                    vk::PipelineStageFlagBits2::eComputeShader,
                                    vk::AccessFlagBits2::eShaderStorageWrite,
                                    vk::PipelineStageFlagBits2::eFragmentShader,
                                    vk::AccessFlagBits2::eShaderSampledRead);
        });
    graph.add_pass("Temporal shadow resolve",
                   {"frame.inputs", "shadow.raw_visibility", "scene.surface", "shadow.history",
                    "shadow.frame"},
                   {"shadow.temporal_visibility", "shadow.temporal_surface"},
                   [this, &resources, extent, scene](CommandBuffer &cmd) {
                       cmd.bind_descriptor_heap(*resources.descriptor_heap);
                       resolve_history(cmd, resources, extent);
                       finish_frame(scene->camera, scene->shadow_lights(), scene->draws);
                   });
    if (scene->graphics.shadow_filter)
        graph.add_in_place_pass("Spatial shadow filter",
                                {"shadow.temporal_visibility", "scene.surface", "frame.uniforms"},
                                "shadow.raw_visibility", "shadow.filtered_visibility",
                                [this, &resources, extent](CommandBuffer &cmd) {
                                    cmd.bind_descriptor_heap(*resources.descriptor_heap);
                                    filter_history(cmd, resources, extent);
                                });
}

void RayQueryShadows::ensure_attachments(FrameResources &resources, vk::Extent2D extent) const
{
    auto &images = *resources.attachments;
    if (!images.shadow_visibility) {
        vk::ImageAspectFlags depth_aspects = vk::ImageAspectFlagBits::eDepth;
        if (depth_format_ == vk::Format::eD32SfloatS8Uint ||
            depth_format_ == vk::Format::eD24UnormS8Uint) {
            // separateDepthStencilLayouts is not enabled: transition both aspects
            // of a combined format even though only depth is attached.
            depth_aspects |= vk::ImageAspectFlagBits::eStencil;
        }
        images.shadow_visibility.emplace(
            *device_, vk::Format::eR32G32B32A32Uint, extent, 1, vk::SampleCountFlagBits::e1,
            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                vk::ImageUsageFlagBits::eStorage,
            vk::ImageAspectFlagBits::eColor);
        images.scene_surface.emplace(
            *device_, vk::Format::eR32G32B32A32Sfloat, extent, 1, vk::SampleCountFlagBits::e1,
            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
            vk::ImageAspectFlagBits::eColor);
        images.shadow_depth.emplace(*device_, depth_format_, extent, 1, vk::SampleCountFlagBits::e1,
                                    vk::ImageUsageFlagBits::eDepthStencilAttachment, depth_aspects);
    }
}

void RayQueryShadows::record_surface(CommandBuffer &cmd, FrameResources &resources,
                                     vk::Extent2D extent, std::span<DrawItem const> draws,
                                     vk::AttachmentStoreOp visibility_store,
                                     vk::AttachmentStoreOp surface_store) const
{
    auto const &commands = cmd.raii();
    auto const &images = *resources.attachments;
    auto const &visibility = *images.shadow_visibility;
    auto const &depth = *images.shadow_depth;
    auto const &surface = *images.scene_surface;
    constexpr auto depth_stages = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                  vk::PipelineStageFlagBits2::eLateFragmentTests;
    visibility.transition_layout(
        commands, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader |
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageRead |
            vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite);
    surface.transition_layout(
        commands, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader |
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite);
    depth.transition_layout(commands, vk::ImageLayout::eUndefined,
                            vk::ImageLayout::eDepthStencilAttachmentOptimal, depth_stages,
                            vk::AccessFlagBits2::eDepthStencilAttachmentWrite, depth_stages,
                            vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                vk::AccessFlagBits2::eDepthStencilAttachmentWrite);
    // A pixel with no center-covered surface defaults to lit for MSAA edge samples.
    vk::RenderingAttachmentInfo const color_attachment{
        .imageView = *visibility.view(),
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = visibility_store,
        .clearValue = vk::ClearValue{}.setColor(vk::ClearColorValue{
            std::array<std::uint32_t, 4>{0xffffffffU, 0xffffffffU, 0x0000ffffU, 0U}}),
    };
    vk::RenderingAttachmentInfo const depth_attachment{
        .imageView = *depth.view(),
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eDontCare,
        .clearValue = vk::ClearValue{}.setDepthStencil({.depth = 1.0F, .stencil = 0}),
    };
    vk::RenderingInfo rendering{
        .renderArea = {.offset = {0, 0}, .extent = extent},
        .layerCount = 1,
        .pDepthAttachment = &depth_attachment,
    };
    vk::RenderingAttachmentInfo const surface_attachment{
        .imageView = *surface.view(),
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = surface_store,
        .clearValue = vk::ClearValue{}.setColor(vk::ClearColorValue{0.0F, 0.0F, 0.0F, -1.0F}),
    };
    std::array const attachments{color_attachment, surface_attachment};
    rendering.setColorAttachments(attachments);
    commands.beginRendering(rendering);
    set_graphics_state(commands, visibility_state_);
    commands.setViewportWithCount(vk::Viewport{
        .y = static_cast<float>(extent.height),
        .width = static_cast<float>(extent.width),
        .height = -static_cast<float>(extent.height),
        .minDepth = 0.0F,
        .maxDepth = 1.0F,
    });
    commands.setScissorWithCount(vk::Rect2D{.offset = {0, 0}, .extent = extent});
    // LESS resolves coplanar ties before any rays are dispatched.
    surface_shaders_.bind_to_command_buffer(cmd);
    for (std::size_t i = 0; i < draws.size(); ++i) {
        auto const &item = draws[i];
        // Transparent water must not replace the opaque receiver behind it.
        if (item.water.grid || item.outside_view || item.view_index_count == 0)
            continue;
        commands.setFrontFace(glm::determinant(glm::mat3{item.model_matrix}) < 0.0F
                                  ? vk::FrontFace::eClockwise
                                  : vk::FrontFace::eCounterClockwise);
        bool const moving = item.skin_palette || i >= previous_draws_.size() ||
                            previous_draws_[i].geometry != item.geometry_identity() ||
                            previous_draws_[i].model_matrix != item.model_matrix;
        VisibilityPushData const pass{
            .camera = resources.camera_index,
            .object = resources.objects.indices[i],
            .surface_id = static_cast<std::uint32_t>(i + 1),
            .moving = moving ? 1U : 0U,
        };
        cmd.push_data(std::span{&pass, 1});
        item.mesh->draw(commands, item.view_index_count);
    }
    commands.endRendering();
}

void RayQueryShadows::prepare_frame(CommandBuffer &cmd, FrameResources &resources,
                                    vk::Extent2D extent, std::span<scene::Light const> lights,
                                    std::span<DrawItem const> draws)
{
    auto const &command_buffer = cmd.raii();

    ensure_attachments(resources, extent);
    resources.pass_data.current_visibility = resources.image_index(
        resources.shadow_visibility_index, *resources.attachments->shadow_visibility);
    resources.pass_data.current_surface =
        resources.image_index(resources.surface_index, *resources.attachments->scene_surface);
    prepare_history(command_buffer, resources, extent);
    bool const same_topology = std::ranges::equal(
        draws, previous_draws_, [](DrawItem const &current, PreviousDraw const &previous) {
            return current.geometry_identity() == previous.geometry &&
                   current.casts_shadow == previous.casts_shadow &&
                   current.view_index_count == previous.view_index_count;
        });
    TemporalShadowData const temporal{
        .previous_view_projection = previous_view_projection_,
        .frame_info = {history_valid_ && same_topology &&
                               std::ranges::equal(lights, previous_lights_)
                           ? 1U
                           : 0U,
                       sequence_++, 32U, static_cast<std::uint32_t>(lights.size())},
    };
    resources.temporal_buffer.upload(std::as_bytes(std::span{&temporal, 1}));
}

void RayQueryShadows::finish_frame(scene::FpsCamera const &camera,
                                   std::span<scene::Light const> lights,
                                   std::span<DrawItem const> draws)
{
    history_write_index_ ^= 1U;
    history_valid_ = true;
    previous_view_projection_ = camera.view_projection_matrix();
    previous_draws_.clear();
    previous_draws_.reserve(draws.size());
    for (auto const &draw : draws)
        previous_draws_.push_back({draw.geometry_identity(), draw.model_matrix, draw.casts_shadow,
                                   draw.view_index_count});
    previous_lights_.assign(lights.begin(), lights.end());
}

} // namespace lc1
