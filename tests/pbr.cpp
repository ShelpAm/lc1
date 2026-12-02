#include "character-input.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/image.hpp"
#include "render-device.hpp"
#include <bit>
#include <functional>
#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_impl_vulkan.h>

#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/debug/pbr-showcase.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/session/save.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/scene/camera.hpp"
#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/scene/lights/point-light.hpp"
#include "lc1/scene/lights/sphere-light.hpp"
#include "lc1/scene/lights/spot-light.hpp"
#include "lc1/scene/model-instance.hpp"
#include "lc1/scene/model.hpp"
#include "lc1/vk/render/graphics-shaders.hpp"
#include "lc1/vk/render/graphics-state.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/render/renderer.hpp"

#include "lc1/game/camera/oblique-camera-controller.hpp"
#include "lc1/game/continent/view.hpp"

#include "lc1/platform/window.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/surface.hpp"
#include "lc1/vk/resources/gpu-font.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"

#include <glm/gtc/packing.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {

void check(bool condition, std::string const &message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void near(float actual, float expected, std::string const &message, float tolerance = 0.003F)
{
    check(std::isfinite(actual) &&
              std::abs(actual - expected) <= tolerance * std::max(1.0F, expected),
          message + ": got " + std::to_string(actual) + ", expected " + std::to_string(expected));
}

void rejects(auto &&operation, std::string const &message)
{
    bool rejected = false;
    try {
        operation();
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected, message);
}

struct Capture {
    vk::Extent2D extent;
    std::vector<std::uint8_t> output;
    std::vector<glm::vec4> hdr;

    glm::vec3 center() const { return hdr[(extent.height / 2) * extent.width + extent.width / 2]; }
};

Capture
capture(lc1::Device const &device, lc1::Renderer &renderer, lc1::FrameResources &frame,
        lc1::scene::FpsCamera &camera, lc1::scene::Scene const &scene,
        vk::Extent2D extent = {.width = 65, .height = 65}, lc1::OutputSettings settings = {},
        vk::Format format = vk::Format::eR8G8B8A8Unorm, lc1::TextFrameInput text = {},
        double *gpu_ms = nullptr,
        std::function<void(lc1::CommandBuffer &, lc1::GpuImage const &)> const &overlay = {})
{
    std::optional<vk::raii::QueryPool> timing;
    if (gpu_ms)
        timing.emplace(device.raii().createQueryPool(
            {.queryType = vk::QueryType::eTimestamp, .queryCount = 2}));
    lc1::GpuImage output{device,
                         format,
                         extent,
                         1,
                         vk::SampleCountFlagBits::e1,
                         vk::ImageUsageFlagBits::eColorAttachment |
                             vk::ImageUsageFlagBits::eTransferSrc,
                         vk::ImageAspectFlagBits::eColor};
    auto const ldr_bytes = vk::DeviceSize{extent.width} * extent.height * 4;
    // RGBA16F copies require an offset aligned to their 8-byte texel size.
    auto const hdr_offset = (ldr_bytes + 7) & ~vk::DeviceSize{7};
    auto readback = device.allocator().createBuffer(
        {.size = hdr_offset + ldr_bytes * 2, .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    camera.set_aspect_ratio(static_cast<float>(extent.width) / extent.height);
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &wrapped) {
        auto const &commands = wrapped.raii();
        output.transition_layout(commands, vk::ImageLayout::eUndefined,
                                 vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::PipelineStageFlagBits2::eNone, {},
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite);
        if (timing) {
            commands.resetQueryPool(**timing, 0, 2);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, **timing, 0);
        }
        renderer.record(wrapped, frame, {&output.view(), extent}, scene, camera, settings, text);
        if (overlay)
            overlay(wrapped, output);
        if (timing)
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, **timing, 1);
        output.transition_layout(commands, vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::ImageLayout::eTransferSrcOptimal,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite,
                                 vk::PipelineStageFlagBits2::eCopy,
                                 vk::AccessFlagBits2::eTransferRead);
        vk::BufferImageCopy region{
            .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
            .imageExtent = {.width = extent.width, .height = extent.height, .depth = 1}};
        commands.copyImageToBuffer(*output.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                                   region);
        frame.hdr_image->transition_layout(
            commands, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
            vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead);
        region.bufferOffset = hdr_offset;
        commands.copyImageToBuffer(*frame.hdr_image->raii(), vk::ImageLayout::eTransferSrcOptimal,
                                   *readback, region);
        frame.hdr_image->transition_layout(
            commands, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
        vk::MemoryBarrier2 const host_barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                              .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                              .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                              .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(host_barrier));
    });
    if (timing) {
        std::array<std::uint64_t, 2> timestamps{};
        check(timing->getResults(0, 2, sizeof(timestamps), timestamps.data(), sizeof(std::uint64_t),
                                 vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait) ==
                  vk::Result::eSuccess,
              "GPU timestamps available after submission completion");
        *gpu_ms = static_cast<double>(timestamps[1] - timestamps[0]) *
                  device.raii_physical().getProperties().limits.timestampPeriod / 1e6;
    }
    Capture result{extent, std::vector<std::uint8_t>(ldr_bytes), {}};
    readback.getAllocation().copyToMemory(0, result.output.data(), ldr_bytes);
    std::vector<std::uint16_t> half(extent.width * extent.height * 4);
    readback.getAllocation().copyToMemory(hdr_offset, half.data(),
                                          half.size() * sizeof(std::uint16_t));
    for (std::size_t i = 0; i < half.size(); i += 4) {
        glm::vec4 color;
        for (int c = 0; c < 4; ++c) {
            color[c] = glm::unpackHalf1x16(half[i + c]);
            check(std::isfinite(color[c]), "nonfinite HDR pixel");
        }
        result.hdr.push_back(color);
    }
    return result;
}

Capture capture(lc1::Device const &device, lc1::Renderer &renderer, lc1::FrameResources &frame,
                lc1::scene::FpsCamera &camera, std::span<lc1::scene::Light const> lights,
                std::span<lc1::scene::SceneModel const> draws,
                vk::Extent2D extent = {.width = 65, .height = 65},
                lc1::OutputSettings settings = {}, vk::Format format = vk::Format::eR8G8B8A8Unorm,
                lc1::TextFrameInput text = {})
{
    lc1::scene::Scene scene;
    for (auto const &light : lights)
        scene.add_light(light);
    for (auto const &draw : draws)
        scene.add_model(draw);
    return capture(device, renderer, frame, camera, scene, extent, settings, format, text);
}

float srgb(float value)
{
    return value <= 0.0031308F ? value * 12.92F : 1.055F * std::pow(value, 1.0F / 2.4F) - 0.055F;
}

void check_tone_map(Capture const &result, float exposure, bool encoded)
{
    for (std::size_t i = 0; i < result.hdr.size(); ++i)
        for (int c = 0; c < 3; ++c) {
            float const value = result.hdr[i][c] * exposure;
            float expected = value / (1.0F + value);
            if (encoded)
                expected = srgb(expected);
            near(result.output[i * 4 + c] / 255.0F, expected, "tone mapping after HDR resolve",
                 2.0F / 255);
        }
}

void ddgi_candidate_tests(lc1::Device const &device, lc1::FrameResources &frame)
{
    auto const extent = frame.ddgi_resolved->extent();
    lc1::GraphicsShaders reference{device, "shaders/ddgi-resolve.spv", "ddgiVert",
                                   "ddgiResolveReference"};
    lc1::GraphicsShaders cached{device, "shaders/ddgi-resolve.spv", "ddgiVert", "ddgiResolve"};
    std::array shaders{&reference, &cached};
    auto make_target = [&] {
        return lc1::GpuImage{device,
                             vk::Format::eR32G32B32A32Sfloat,
                             extent,
                             1,
                             vk::SampleCountFlagBits::e1,
                             vk::ImageUsageFlagBits::eColorAttachment |
                                 vk::ImageUsageFlagBits::eTransferSrc,
                             vk::ImageAspectFlagBits::eColor};
    };
    std::array targets{make_target(), make_target()};
    auto const bytes = vk::DeviceSize{extent.width} * extent.height * sizeof(glm::vec4);
    auto readback = device.allocator().createBuffer(
        {.size = bytes * 2, .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    auto queries =
        device.raii().createQueryPool({.queryType = vk::QueryType::eTimestamp, .queryCount = 32});
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &cmd) {
        auto const &commands = cmd.raii();
        cmd.bind_descriptor_heap(*frame.descriptor_heap);
        cmd.push_data(std::span{&*frame.ddgi_index, 1});
        commands.resetQueryPool(*queries, 0, 32);
        for (std::uint32_t i = 0; i < 16; ++i) {
            // Reverse order every pair to reduce ordering and clock-ramp bias.
            std::uint32_t const mode = (i & 1U) ^ ((i / 2U) & 1U);
            auto &target = targets[mode];
            target.transition_layout(commands, vk::ImageLayout::eUndefined,
                                     vk::ImageLayout::eColorAttachmentOptimal,
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite,
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, *queries, i * 2);
            vk::RenderingAttachmentInfo attachment{.imageView = *target.view(),
                                                   .imageLayout =
                                                       vk::ImageLayout::eColorAttachmentOptimal,
                                                   .loadOp = vk::AttachmentLoadOp::eDontCare,
                                                   .storeOp = vk::AttachmentStoreOp::eStore};
            vk::RenderingInfo rendering{.renderArea = {{0, 0}, extent}, .layerCount = 1};
            rendering.setColorAttachments(attachment);
            commands.beginRendering(rendering);
            shaders[mode]->bind_to_command_buffer(cmd);
            lc1::set_graphics_state(commands, {});
            commands.setViewportWithCount(vk::Viewport{.width = static_cast<float>(extent.width),
                                                       .height = static_cast<float>(extent.height),
                                                       .minDepth = 0,
                                                       .maxDepth = 1});
            commands.setScissorWithCount(vk::Rect2D{{0, 0}, extent});
            commands.draw(3, 1, 0, 0);
            commands.endRendering();
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, *queries,
                                     i * 2 + 1);
        }
        for (std::size_t i = 0; i < targets.size(); ++i) {
            targets[i].transition_layout(commands, vk::ImageLayout::eColorAttachmentOptimal,
                                         vk::ImageLayout::eTransferSrcOptimal,
                                         vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                         vk::AccessFlagBits2::eColorAttachmentWrite,
                                         vk::PipelineStageFlagBits2::eCopy,
                                         vk::AccessFlagBits2::eTransferRead);
            vk::BufferImageCopy region{
                .bufferOffset = bytes * i,
                .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                .imageExtent = {extent.width, extent.height, 1}};
            commands.copyImageToBuffer(*targets[i].raii(), vk::ImageLayout::eTransferSrcOptimal,
                                       *readback, region);
        }
        vk::MemoryBarrier2 host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(host));
    });
    std::array<std::uint64_t, 32> stamps{};
    check(queries.getResults(0, 32, sizeof(stamps), stamps.data(), sizeof(std::uint64_t),
                             vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait) ==
              vk::Result::eSuccess,
          "candidate timestamps available");
    std::array<double, 2> milliseconds{};
    double const scale = device.raii_physical().getProperties().limits.timestampPeriod / 1e6;
    for (unsigned i = 0; i < 16; ++i)
        milliseconds[(i & 1U) ^ ((i / 2U) & 1U)] += (stamps[i * 2 + 1] - stamps[i * 2]) * scale / 8;
    std::vector<glm::vec4> values(extent.width * extent.height * 2);
    readback.getAllocation().copyToMemory(0, values.data(), bytes * 2);
    float maximum_error = 0;
    auto const count = extent.width * extent.height;
    for (std::size_t i = 0; i < count; ++i)
        for (int c = 0; c < 3; ++c)
            maximum_error = std::max(maximum_error, std::abs(values[i][c] - values[i + count][c]));
    check(maximum_error < 1e-5F, "candidate cache must preserve the full emission integral");
    std::cout << "DDGI resolve A/B " << extent.width << 'x' << extent.height << ": full "
              << milliseconds[0] << " ms, spatial cache " << milliseconds[1]
              << " ms, max RGB error " << maximum_error << std::endl;
}

void ddgi_surface_test(lc1::Device const &device)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    constexpr vk::Extent2D extent{33, 29};
    // The lower corner of the octahedral map is a legitimate normal encoded as exactly zero.
    constexpr glm::vec3 normal{-0.00001F, -0.00001F, -1.0F};
    std::array const vertices{lc1::Vertex{.position = {-1, -1, 0}, .normal = normal, .uv = {}},
                              lc1::Vertex{.position = {1, -1, 0}, .normal = normal, .uv = {}},
                              lc1::Vertex{.position = {0, 1, 0}, .normal = normal, .uv = {}}};
    std::array<std::uint32_t, 3> const indices{0, 1, 2};
    lc1::scene::GpuModel triangle{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                               std::span<std::uint32_t const>{indices}}};
    lc1::MaterialInfo material;
    lc1::scene::Scene scene;
    scene.add_model({.model = &triangle, .material = &material, .casts_shadow = false});
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.sky_radiance = {0.1F, 0.1F, 0.1F}});
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 3});
    camera.look_at({0, 0, 0});
    auto frame = renderer.make_frame_resources(1);
    capture(device, renderer, frame, camera, scene, extent);

    // Give only the test slot transfer access. The normal passes update its descriptors.
    std::array slots{&frame.shadow.visibility, &frame.scene_surface, &frame.ddgi_resolved};
    for (auto *slot : slots) {
        auto const format = slot->value().format();
        auto const size = slot->value().extent();
        slot->emplace(device, format, size, 1, vk::SampleCountFlagBits::e1,
                      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                          vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor);
    }
    auto const half = frame.ddgi_resolved->extent();
    std::vector<glm::uvec4> raw(extent.width * extent.height);
    std::vector<glm::vec4> surfaces(raw.size()), resolved(half.width * half.height);
    auto const full_bytes = raw.size() * sizeof(raw.front());
    auto const half_bytes = resolved.size() * sizeof(resolved.front());
    auto readback = device.allocator().createBuffer(
        {.size = full_bytes * 2 + half_bytes, .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    lc1::GpuImage output{device,
                         vk::Format::eR8G8B8A8Unorm,
                         extent,
                         1,
                         vk::SampleCountFlagBits::e1,
                         vk::ImageUsageFlagBits::eColorAttachment,
                         vk::ImageAspectFlagBits::eColor};
    lc1::RenderGraph graph;
    renderer.add_passes(graph, frame, {&output.view(), extent}, scene, camera);
    // Reading raw visibility forces this comparison (and DDGI) before the in-place spatial filter.
    graph.add_pass(
        "Compare receiver and DDGI coverage",
        {"shadow.raw_visibility", "scene.surface", "ddgi.irradiance"}, {},
        [&](lc1::CommandBuffer &wrapped) {
            auto const &cmd = wrapped.raii();
            vk::DeviceSize offset = 0;
            for (auto *slot : slots) {
                auto const &image = slot->value();
                auto const size = image.extent();
                image.transition_layout(cmd, vk::ImageLayout::eShaderReadOnlyOptimal,
                                        vk::ImageLayout::eTransferSrcOptimal,
                                        vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                                            vk::PipelineStageFlagBits2::eFragmentShader,
                                        vk::AccessFlagBits2::eColorAttachmentWrite |
                                            vk::AccessFlagBits2::eShaderSampledRead,
                                        vk::PipelineStageFlagBits2::eCopy,
                                        vk::AccessFlagBits2::eTransferRead);
                cmd.copyImageToBuffer(
                    *image.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                    vk::BufferImageCopy{
                        .bufferOffset = offset,
                        .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                             .layerCount = 1},
                        .imageExtent = {size.width, size.height, 1}});
                image.transition_layout(
                    cmd, vk::ImageLayout::eTransferSrcOptimal,
                    vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                    vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eFragmentShader,
                    vk::AccessFlagBits2::eShaderSampledRead);
                offset += size.width * size.height * sizeof(glm::vec4);
            }
        });
    if (auto compiled = graph.compile(); !compiled)
        throw std::runtime_error(compiled.error());
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &wrapped) {
        output.transition_layout(wrapped.raii(), vk::ImageLayout::eUndefined,
                                 vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::PipelineStageFlagBits2::eNone, {},
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite);
        graph.execute(wrapped);
        vk::MemoryBarrier2 const host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                      .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                      .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        wrapped.raii().pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(host));
    });
    readback.getAllocation().copyToMemory(0, raw.data(), full_bytes);
    readback.getAllocation().copyToMemory(full_bytes, surfaces.data(), full_bytes);
    readback.getAllocation().copyToMemory(full_bytes * 2, resolved.data(), half_bytes);
    std::size_t covered = 0;
    for (std::uint32_t y = 0; y < half.height; ++y)
        for (std::uint32_t x = 0; x < half.width; ++x) {
            auto const source = (2 * y) * extent.width + 2 * x;
            auto const &light = resolved[y * half.width + x];
            if ((raw[source].z >> 16) != 0) {
                if (surfaces[source].w != 0 || light.a != 1 || !(light.r > 0))
                    throw std::runtime_error(std::format("DDGI receiver ({}, {}): packed normal "
                                                         "{}, resolved alpha {}, irradiance {}",
                                                         x, y, surfaces[source].w, light.a,
                                                         light.r));
                ++covered;
            }
            else {
                check(surfaces[source].w < 0 && light == glm::vec4{0},
                      "an uncovered sample must have no resolved irradiance");
            }
        }
    check(covered > 0 && covered < resolved.size(), "coverage fixture needs both geometry and sky");

    scene.set_diffuse_gi(std::nullopt);
    lc1::RenderGraph disabled;
    renderer.add_passes(disabled, frame, {&output.view(), extent}, scene, camera);
    disabled.add_pass("Read disabled GI", {"ddgi.irradiance"}, {}, [](lc1::CommandBuffer &) {});
    auto missing = disabled.compile();
    check(!missing && missing.error().contains("ddgi.irradiance") &&
              missing.error().contains("no producing pass"),
          "a slot with cached irradiance must not publish it when DDGI is disabled");
}

void ddgi_tests(lc1::Device const &device)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    ddgi_surface_test(device);
    std::array frames{renderer.make_frame_resources(4), renderer.make_frame_resources(4)};
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    camera.set_zfar(100.0F);
    std::array const vertices{
        lc1::Vertex{.position = {-20, -20, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {20, -20, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {20, 20, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-20, 20, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::array<std::uint16_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel plane{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                            std::span<std::uint16_t const>{indices}}};
    std::array<std::uint32_t, 6> const wide_indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel emitter_plane{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                                    std::span<std::uint32_t const>{wide_indices}}};
    lc1::MaterialInfo receiver;
    receiver.parameters.metallic_factor = 0;
    receiver.parameters.roughness_factor = 1;
    receiver.parameters.base_color_factor = {0.5F, 0.5F, 0.5F, 1};
    lc1::scene::Scene scene;
    auto *receiver_model = scene.add_model({.model = &plane, .material = &receiver});
    unsigned frame = 0;
    auto render = [&] {
        return capture(device, renderer, frames[frame++ % 2], camera, scene,
                       {.width = 33, .height = 33})
            .center();
    };
    near(render().r, 0, "DDGI disabled has no ambient floor");
    // Loading another world replaces its frame slots while keeping this renderer and camera.
    {
        lc1::scene::Scene dark_world;
        dark_world.set_diffuse_gi(lc1::scene::DiffuseGi{});
        auto old_slot = renderer.make_frame_resources(0);
        capture(device, renderer, old_slot, camera, dark_world, {.width = 33, .height = 33});
    }
    renderer.reset_history();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.sky_radiance = {0.08F, 0.04F, 0.02F}});
    auto sky = render();
    // Uniform sky has irradiance pi*L on a fully exposed normal. The diffuse
    // receiver reflects albedo*L; tolerate the finite 64-ray/probe estimate.
    near(sky.r, 0.04F, "first frame of a new world uses its own sky irradiance", 0.008F);
    near(sky.g, 0.02F, "DDGI sky RGB", 0.004F);
    near(sky.b, 0.01F, "DDGI sky RGB", 0.002F);
    for (int i = 0; i < 12; ++i)
        sky = render();
    near(sky.r, 0.04F, "DDGI two frame slots share probe history", 0.008F);
    scene.set_diffuse_gi(
        lc1::scene::DiffuseGi{.center = {4, 0, 0}, .sky_radiance = {0.08F, 0.04F, 0.02F}});
    for (int i = 0; i < 8; ++i)
        sky = render();
    near(sky.r, 0.04F, "DDGI scroll retains world-aligned probes", 0.008F);

    // Move the receiver and camera together while keeping the GI center fixed.
    // Every sample outside the old +/-30m volume must still receive sky light.
    // Sweep through all cascade boundaries, including the formerly dark far scene.
    for (float const x : {20.0F, 26.0F, 28.0F, 30.0F, 32.0F, 36.0F, 80.0F, 112.0F, 120.0F, 128.0F,
                          200.0F, 448.0F, 480.0F, 512.0F, 800.0F}) {
        receiver_model->world_transform = glm::translate(glm::mat4{1}, glm::vec3{x, 0, 0});
        camera.set_position({x, 0, 4});
        camera.look_at({x, 0, 0});
        auto const value = render();
        near(value.r, 0.04F, "DDGI cascades keep far receivers lit at x=" + std::to_string(x),
             0.01F);
    }
    // Crossing a grid-cell boundary must retain coarse coverage while fresh near
    // cells fill; this also catches histories accidentally copied across cascades.
    scene.set_diffuse_gi(
        lc1::scene::DiffuseGi{.center = {260, 0, 0}, .sky_radiance = {0.08F, 0.04F, 0.02F}});
    for (int i = 0; i < 8; ++i)
        near(render().r, 0.04F, "DDGI cascade scrolling preserves far light", 0.01F);
    receiver_model->world_transform = glm::mat4{1};
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.sky_radiance = {0.08F, 0.04F, 0.02F}});

    scene.set_diffuse_gi(std::nullopt);
    near(render().r, 0, "DDGI disable does not retain irradiance");
    lc1::MaterialInfo emission;
    emission.parameters.metallic_factor = 0;
    std::array<std::uint8_t, 4> const red_pixel{255, 0, 0, 255};
    lc1::GpuTexture emission_texture{
        device, {.width = 1, .height = 1}, red_pixel, lc1::TextureColorSpace::Srgb};
    emission.emissive.texture = &emission_texture;
    emission.parameters.emissive_factor = {2, 2, 2};
    auto const facing_receiver = glm::rotate(glm::mat4{1}, glm::pi<float>(), glm::vec3{0, 1, 0});
    auto *emitter = scene.add_model(
        {.model = &emitter_plane,
         .material = &emission,
         .world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) * facing_receiver});
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{});
    near(render().r, 0, "default DDGI excludes offscreen emissive lighting");
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{
        .emissive_lighting = true}); // Zero sky: only the emitter can illuminate.
    auto bounced = render();
    check(bounced.r > 0.2F, "DDGI transfers offscreen emitter light to a diffuse receiver");
    near(bounced.g, 0, "DDGI emission bounce preserves color", 0.002F);
    // No sky or other emitter: the same offscreen mesh only contributes while in the TLAS.
    emitter->casts_shadow = false;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, 0, "DDGI excludes emissive geometry removed from the shared ray scene");
    emitter->casts_shadow = true;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, bounced.r, "rejoining the TLAS restores the offscreen emission", 0.005F);
    // A static one-metre LED must not blink when the camera and scene are fixed.
    emitter->world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) * facing_receiver *
                               glm::scale(glm::mat4{1}, glm::vec3{0.025F});
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    float minimum = std::numeric_limits<float>::max();
    float maximum = 0;
    double total = 0;
    for (int i = 0; i < 512; ++i) {
        auto const value = render().r;
        if (i >= 256) {
            minimum = std::min(minimum, value);
            maximum = std::max(maximum, value);
            total += value;
        }
    }
    std::cout << "Static LED: min=" << minimum << " max=" << maximum << " mean=" << total / 256
              << std::endl;
    check(minimum > 0.002F && maximum - minimum < 0.001F,
          "static small LED must remain lit without temporal flashes");
    float previous_brightness = std::numeric_limits<float>::max();
    for (float const distance : {1.0F, 2.0F, 3.0F, 3.9F, 4.1F, 5.0F, 7.9F, 8.1F}) {
        emitter->world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, distance}) *
                                   facing_receiver * glm::scale(glm::mat4{1}, glm::vec3{0.025F});
        scene.set_diffuse_gi(std::nullopt);
        render();
        scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
        float const brightness = render().r;
        // Independent numerical surface integral for a 1x1 Lambert emitter.
        // Albedo .5 times emission 2 equals one; dA is 1/64^2.
        double reference = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                double const u = (x + 0.5) / 64.0 - 0.5;
                double const v = (y + 0.5) / 64.0 - 0.5;
                double const d2 = distance * distance;
                double const r2 = u * u + v * v + d2;
                reference += d2 / (glm::pi<double>() * r2 * r2 * 4096.0);
            }
        check(brightness > 0 && brightness < previous_brightness * 1.1F,
              "LED distance sweep has no dark gaps or large brightness jumps");
        near(brightness, static_cast<float>(reference),
             "LED surface integral at distance " + std::to_string(distance),
             static_cast<float>(reference * 0.3));
        previous_brightness = brightness;
        std::cout << "LED distance " << distance << ": " << brightness << std::endl;
    }
    emitter->world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 2}) * facing_receiver *
                               glm::scale(glm::mat4{1}, glm::vec3{-0.025F, 0.025F, 0.025F});
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, 0.0735F, "mirrored LED preserves its emitting side", 0.005F);
    emission.parameters.emissive_factor = {0, 0, 0};
    check(render().r < 0.001F, "near LED switch-off does not retain a frozen bright value");
    emission.parameters.emissive_factor = {2, 2, 2};
    emitter->world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) * facing_receiver;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    render();
    // Exclude the receiver from shadow rays to isolate the offscreen wall's
    // reflected direct light. Its visible normal faces away from the sun.
    receiver_model->casts_shadow = false;
    emission.parameters.emissive_factor = {0, 0, 0};
    emission.parameters.base_color_factor = {0.9F, 0.1F, 0.1F, 1};
    auto *sun = scene.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.intensity = 3}, .direction = {0, 0, 1}}));
    scene.set_diffuse_gi(std::nullopt);
    near(render().r, 0, "back-facing receiver has no direct sun contribution");
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{});
    auto reflected_sun = render();
    check(reflected_sun.r > 0.05F && reflected_sun.r > reflected_sun.g * 4,
          "DDGI transfers colored diffuse sunlight from an offscreen wall");
    scene.remove_light(sun);
    receiver_model->casts_shadow = true;
    emission.parameters.emissive_factor = {2, 2, 2};
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    render();
    // The blocker is behind the camera: visible receiver geometry is unchanged.
    lc1::MaterialInfo black;
    black.parameters.base_color_factor = {0, 0, 0, 1};
    black.parameters.metallic_factor = 0;
    scene.add_model(
        {.model = &plane,
         .material = &black,
         .world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 4.5F}) * facing_receiver});
    for (int i = 0; i < 256; ++i)
        bounced = render();
    check(bounced.r < 0.03F, "DDGI opaque blocker removes the offscreen emission bounce: " +
                                 std::to_string(bounced.r));
    scene.remove_model(emitter);
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, 0, "DDGI re-enable initializes a black unlit scene");
    device.wait_idle();
    std::cout << "DDGI sky, emission bounce, occlusion, scrolling, frame slots and surface "
                 "coverage passed\n";
}

void material_tests(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    auto frame = renderer.make_frame_resources(1);
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    camera.set_zfar(1000.0F);
    std::array const vertices{
        lc1::Vertex{.position = {-10, -10, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {10, -10, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {10, 10, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-10, 10, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel mesh{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                           std::span<std::uint32_t const>{indices}}};
    auto const sun = lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.intensity = 1}, .direction = {0, 0, -1}});
    std::array lights{sun};
    auto render_material = [&](lc1::MaterialInfo const &info,
                               std::span<lc1::scene::Light const> active_lights,
                               lc1::OutputSettings settings = {}) {
        auto material = info;
        std::array draws{
            lc1::scene::SceneModel{.model = &mesh, .material = &material, .depth_bias = false}};
        return capture(device, renderer, frame, camera, active_lights, draws,
                       {.width = 65, .height = 65}, settings);
    };
    lc1::MaterialInfo info;
    info.parameters.base_color_factor = {0.8F, 0.2F, 0.05F, 1};
    info.parameters.roughness_factor = 1;
    for (float const metallic : {0.0F, 0.5F, 1.0F}) {
        info.parameters.metallic_factor = metallic;
        auto const result = render_material(info, lights);
        // Closed-form normal-incidence reference at roughness 1; independent of
        // shader's optimized D/G implementation. The 1x center ray hits the origin.
        for (int c = 0; c < 3; ++c) {
            float const base = info.parameters.base_color_factor[c];
            float const f0 = 0.04F * (1 - metallic) + base * metallic;
            float const expected = ((1 - f0) * (1 - metallic) * base + f0 / 4) / glm::pi<float>();
            near(result.center()[c], expected, "normal-incidence BRDF");
        }
        check_tone_map(result, 1, false);
    }
    auto const dark = render_material(info, {});
    near(dark.center().r, 0, "unlit metal has no fixed ambient");
    info.parameters.emissive_factor = {4, 2, 0.5F};
    auto const emission = render_material(info, {});
    near(emission.center().r, 4, "HDR emission must exceed one");
    near(emission.center().b, 0.5F, "emissive fallback is white");
    check_tone_map(emission, 1, false);
    check_tone_map(render_material(info, {}, {.exposure = 2}), 2, false);
    check_tone_map(render_material(info, {}, {.encoding = lc1::OutputEncoding::Srgb}), 1, true);
    info.parameters.emissive_factor = {0, 0, 0};

    std::array<std::uint8_t, 4> const gray{128, 128, 128, 255};
    lc1::GpuTexture color{device, {.width = 1, .height = 1}, gray, lc1::TextureColorSpace::Srgb};
    lc1::GpuTexture data{device, {.width = 1, .height = 1}, gray, lc1::TextureColorSpace::Linear};
    info.parameters.emissive_factor = {1, 1, 1};
    info.emissive.texture = &color;
    float const decoded = std::pow((128.0F / 255 + 0.055F) / 1.055F, 2.4F);
    near(render_material(info, {}).center().r, decoded, "sRGB texture decodes once");
    info.emissive.texture = &data;
    rejects([&] { lc1::validate_material(info); }, "linear emissive texture must be rejected");
    info.emissive.texture = nullptr;
    info.parameters.emissive_factor = {0, 0, 0};

    std::array<std::uint8_t, 4> const packed{231, 128, 64, 255};
    lc1::GpuTexture mr{device, {.width = 1, .height = 1}, packed, lc1::TextureColorSpace::Linear};
    info.parameters.roughness_factor = 0.8F;
    info.parameters.metallic_factor = 0.7F;
    info.metallic_roughness.texture = &mr;
    auto const textured = render_material(info, lights).center();
    info.metallic_roughness.texture = nullptr;
    info.parameters.roughness_factor *= 128.0F / 255;
    info.parameters.metallic_factor *= 64.0F / 255;
    auto const factored = render_material(info, lights).center();
    for (int c = 0; c < 3; ++c)
        near(textured[c], factored[c], "linear MR G/B channels and factors");
    info.base_color.texture = &color;
    auto const base_textured = render_material(info, lights).center();
    info.base_color.texture = nullptr;
    info.parameters.base_color_factor *= glm::vec4{decoded, decoded, decoded, 1};
    auto const base_factored = render_material(info, lights).center();
    for (int c = 0; c < 3; ++c)
        near(base_textured[c], base_factored[c], "base texture times factor");

    info.parameters.roughness_factor = 0;
    auto const sharp = render_material(info, lights);
    check(sharp.center().r > 1, "sharp highlights must remain HDR");
    info.parameters.roughness_factor = 0.045F;
    near(render_material(info, lights).center().r, sharp.center().r, "roughness lower bound");
    info.parameters.roughness_factor = 1;
    auto const direct = render_material(info, lights).center();
    std::array const local_lights{
        lc1::scene::to_light(
            lc1::scene::PointLight{.base = {.intensity = 16}, .position = {0, 0, 4}}),
        lc1::scene::to_light(lc1::scene::SpotLight{.base = {.intensity = 16},
                                                   .position = {0, 0, 4},
                                                   .direction = {0, 0, -1},
                                                   .inner_angle = 0.2F,
                                                   .outer_angle = 0.5F}),
        lc1::scene::to_light(lc1::scene::SphereLight{
            .base = {.intensity = 16}, .position = {0, 0, 4}, .radius = 0})};
    for (auto const &light : local_lights)
        near(render_material(info, std::span{&light, 1}).center().r, direct.r,
             "light attenuation applied once");
    lights[0].direction = {0, 0, 1};
    near(render_material(info, lights).center().r, 0, "back light contributes no BRDF");
    lights[0] = sun;
    camera.set_position({100, 0, 0.1F});
    camera.look_at({0, 0, 0});
    render_material(info, lights); // Every captured pixel is checked for finite HDR.

    info.parameters.roughness_factor = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { lc1::validate_material(info); }, "NaN material must be rejected");
    info.parameters.roughness_factor = 1;
    rejects([&] { render_material(info, {}, {.exposure = 0}); },
            "invalid exposure must be rejected");
}

void mutable_material_tests(lc1::Device const &device)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto first_frame = renderer.make_frame_resources(2);
    auto second_frame = renderer.make_frame_resources(2);
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    std::array const vertices{
        lc1::Vertex{.position = {-0.5F, -0.5F, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {0.5F, -0.5F, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {0.5F, 0.5F, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-0.5F, 0.5F, 0}, .normal = {0, 0, 1}, .uv = {0, 1}},
    };
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel mesh{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                           std::span<std::uint32_t const>{indices}}};
    lc1::MaterialInfo left{.parameters = {.emissive_factor = {1, 0, 0}}};
    lc1::MaterialInfo right{.parameters = {.emissive_factor = {0, 1, 0}}};
    std::array draws{
        lc1::scene::SceneModel{.model = &mesh,
                               .material = &left,
                               .world_transform =
                                   glm::translate(glm::mat4{1}, glm::vec3{-0.8F, 0, 0}),
                               .casts_shadow = false,
                               .depth_bias = false},
        lc1::scene::SceneModel{.model = &mesh,
                               .material = &right,
                               .world_transform =
                                   glm::translate(glm::mat4{1}, glm::vec3{0.8F, 0, 0}),
                               .casts_shadow = false,
                               .depth_bias = false},
    };
    auto check_pair = [&](lc1::FrameResources &frame, glm::vec3 expected_left,
                          glm::vec3 expected_right) {
        auto const result = capture(device, renderer, frame, camera, {}, draws);
        for (int channel = 0; channel < 3; ++channel) {
            near(result.hdr[32 * 65 + 16][channel], expected_left[channel], "left draw material");
            near(result.hdr[32 * 65 + 48][channel], expected_right[channel], "right draw material");
        }
    };
    check_pair(first_frame, {1, 0, 0}, {0, 1, 0});
    left.parameters.emissive_factor = {0, 0, 1};
    check_pair(second_frame, {0, 0, 1}, {0, 1, 0});
    check_pair(first_frame, {0, 0, 1}, {0, 1, 0});
    draws[1].material = &left; // Shared CPU material, independent draw buffers.
    left.parameters.emissive_factor = {1, 0.5F, 0};
    check_pair(first_frame, {1, 0.5F, 0}, {1, 0.5F, 0});
    std::array<std::uint8_t, 4> const cyan{0, 255, 255, 255};
    lc1::GpuTexture texture{device, {1, 1}, cyan, lc1::TextureColorSpace::Srgb};
    left.parameters.emissive_factor = {1, 1, 1};
    left.emissive.texture = &texture;
    check_pair(first_frame, {0, 1, 1}, {0, 1, 1});
    left.emissive.texture = nullptr;
    check_pair(first_frame, {1, 1, 1}, {1, 1, 1});
    auto small_frame = renderer.make_frame_resources(1);
    rejects([&] { capture(device, renderer, small_frame, camera, {}, draws); },
            "draw capacity overflow must fail before upload");
}

void normal_map_tests(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    auto frame = renderer.make_frame_resources(1);
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    camera.set_zfar(100);
    std::vector<lc1::Vertex> vertices{
        {.position = {-10, -10, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        {.position = {10, -10, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        {.position = {10, 10, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        {.position = {-10, 10, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel no_tangents{lc1::GpuMesh{device, vertices, indices}};
    lc1::generate_tangents(vertices, indices);
    lc1::scene::GpuModel mesh{lc1::GpuMesh{device, vertices, indices}};
    check(mesh.meshes()[0].has_tangents() && !no_tangents.meshes()[0].has_tangents(),
          "mesh tangent availability");
    std::array const tilt_pixel = std::array<std::uint8_t, 4>{204, 179, 229, 255};
    std::array<std::uint8_t, 4> const flat_pixel{128, 128, 255, 255};
    lc1::GpuTexture tilt{
        device, {.width = 1, .height = 1}, tilt_pixel, lc1::TextureColorSpace::Linear};
    lc1::GpuTexture flat{
        device, {.width = 1, .height = 1}, flat_pixel, lc1::TextureColorSpace::Linear};
    lc1::GpuTexture wrong_space{device, {.width = 1, .height = 1}, tilt_pixel};
    lc1::MaterialInfo info;
    info.parameters = {.base_color_factor = {0.45F, 0.3F, 0.18F, 1},
                       .metallic_factor = 0,
                       .roughness_factor = 0.7F};
    std::array lights{lc1::scene::to_light(lc1::scene::DirectionalLight{
        .base = {.intensity = 2}, .direction = glm::normalize(glm::vec3{-0.3F, -0.4F, -1})})};
    auto render = [&](lc1::scene::GpuModel const &geometry, lc1::MaterialInfo const &parameters,
                      glm::mat4 transform = glm::mat4{1}) {
        auto material = parameters;
        std::array draws{lc1::scene::SceneModel{.model = &geometry,
                                                .material = &material,
                                                .world_transform = transform,
                                                .depth_bias = false}};
        return capture(device, renderer, frame, camera, lights, draws);
    };
    auto const baseline = render(no_tangents, info).center();
    info.normal.texture = &flat;
    auto const flat_result = render(mesh, info).center();
    for (int c = 0; c < 3; ++c)
        near(flat_result[c], baseline[c], "flat normal map (RGBA8 neutral quantization)");
    info.normal.texture = &tilt;
    info.parameters.normal_scale = 0;
    auto const disabled = render(mesh, info).center();
    for (int c = 0; c < 3; ++c)
        near(disabled[c], baseline[c], "normal scale zero", 1e-6F);
    info.parameters.normal_scale = 1;
    rejects([&] { render(no_tangents, info); }, "normal map requires a valid tangent mesh");
    info.normal.texture = &wrong_space;
    rejects([&] { lc1::validate_material(info); }, "normal texture must be linear");
    info.normal.texture = &tilt;

    auto reference_case = [&](std::vector<lc1::Vertex> source, glm::mat4 model, float scale) {
        auto source_indices = indices;
        lc1::generate_tangents(source, source_indices);
        lc1::scene::GpuModel source_mesh{lc1::GpuMesh{device, source, source_indices}};
        auto const linear = glm::mat3{model};
        auto const n = glm::normalize(glm::transpose(glm::inverse(linear)) * source[0].normal);
        auto const raw_t = linear * glm::vec3{source[0].tangent};
        auto const t = glm::normalize(raw_t - n * glm::dot(n, raw_t));
        auto const sign = source[0].tangent.w * (glm::determinant(linear) < 0 ? -1.0F : 1.0F);
        auto const b = glm::cross(n, t) * sign;
        glm::vec3 sampled{tilt_pixel[0], tilt_pixel[1], tilt_pixel[2]};
        sampled = sampled / 255.0F * 2.0F - 1.0F;
        sampled.x *= scale;
        sampled.y *= scale;
        auto const reference_normal = glm::normalize(t * sampled.x + b * sampled.y + n * sampled.z);
        // Independent reference: bake that world-space shading normal into the mesh
        // and use the ordinary no-map shader path. Geometry/lighting remain identical.
        auto reference_vertices = source;
        for (auto &vertex : reference_vertices) {
            vertex.position = glm::vec3{model * glm::vec4{vertex.position, 1}};
            vertex.normal = reference_normal;
            vertex.tangent = glm::vec4{0};
        }
        auto reference_indices = source_indices;
        if (glm::determinant(linear) < 0)
            for (std::size_t i = 0; i < reference_indices.size(); i += 3)
                std::swap(reference_indices[i + 1], reference_indices[i + 2]);
        lc1::scene::GpuModel reference_mesh{
            lc1::GpuMesh{device, reference_vertices, reference_indices}};
        info.parameters.normal_scale = scale;
        auto const actual = render(source_mesh, info, model).center();
        auto reference_info = info;
        reference_info.normal.texture = nullptr;
        auto const expected = render(reference_mesh, reference_info).center();
        for (int c = 0; c < 3; ++c)
            near(actual[c], expected[c], "TBN mapping vs world-normal reference", 0.005F);
    };
    reference_case(vertices, glm::mat4{1}, 1);
    reference_case(vertices, glm::scale(glm::mat4{1}, glm::vec3{-1, 1, 1}), 1);
    auto const transform = glm::rotate(glm::mat4{1}, 0.35F, glm::vec3{0, 1, 0}) *
                           glm::scale(glm::mat4{1}, glm::vec3{-2, 0.65F, 1.3F});
    reference_case(vertices, transform, 2);
    // A diagonal tangent distinguishes linear T transformation from the incorrect
    // inverse-transpose choice, which axis-aligned tangents alone would not expose.
    auto diagonal_uv = vertices;
    for (auto &vertex : diagonal_uv)
        vertex.uv = {vertex.uv.x + vertex.uv.y, vertex.uv.y - vertex.uv.x};
    reference_case(diagonal_uv, transform, 2);
    auto mirrored_uv = vertices;
    for (auto &vertex : mirrored_uv)
        vertex.uv.x = 1 - vertex.uv.x;
    reference_case(mirrored_uv, glm::mat4{1}, 1);
    reference_case(mirrored_uv, transform, 2);
    info.parameters.normal_scale = 2;
    lights[0].direction = glm::normalize(glm::vec3{-1, 0, 0.1F});
    near(render(mesh, info).center().r, 0,
         "normal map must not light the geometric back hemisphere");
}

void model_animation_test(lc1::Device const &device)
{
    lc1::scene::GpuModel const model{
        device, [] {
            std::vector<lc1::Vertex> vertices{
                {.position = {-0.3F, -0.3F, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
                {.position = {0.3F, -0.3F, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
                {.position = {0.3F, 0.3F, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
                {.position = {-0.3F, 0.3F, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
            std::vector<lc1::scene::Mesh> meshes;
            meshes.emplace_back(vertices, std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3});
            meshes.emplace_back(std::move(vertices), std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3});
            return lc1::scene::Model{
                std::move(meshes),
                {{.mesh_index = 0},
                 {.parent_index = 0, .transform = {.translation = {-1, 0, 0}}, .mesh_index = 0},
                 {.transform = {.translation = {100, 0, 0}}, .mesh_index = 1}},
                {{.name = "Move",
                  .channels = {
                      {.times = {0, 1}, .values = std::vector<glm::vec3>{{0, 0, 0}, {2, 0, 0}}}}}}};
        }()};
    auto const &definition = model.definition();
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(definition.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    lc1::MaterialInfo material;
    material.parameters.base_color_factor = {0, 0, 0, 1};
    material.parameters.emissive_factor = {2, 0, 0};
    lc1::scene::Scene instance;
    lc1::scene::Scene other;
    auto *body = instance.add_model({.model = &model, .material = &material});
    auto *other_body = other.add_model({.model = &model, .material = &material});
    body->casts_shadow = false;
    body->depth_bias = true;
    auto const snapshot = instance.draws();
    check(!snapshot[0].casts_shadow && snapshot[0].depth_bias,
          "model draw extraction preserves shadow and depth bias flags");
    body->world_transform[3].x = 5;
    check(snapshot[0].model_matrix[3].x == 0 && instance.draws()[0].model_matrix[3].x == 5,
          "draw snapshots retain their submitted world transforms");
    body->visible = false;
    check(instance.draws().empty() && instance.draw_count() == 3,
          "hidden models retain their expanded draw capacity");
    body->visible = true;
    body->world_transform = glm::mat4{1};
    body->casts_shadow = true;
    body->depth_bias = false;
    auto render = [&](lc1::scene::Scene const &current) {
        auto const draws = current.draws();
        check(current.draw_count() == 3, "scene capacity counts repeated mesh nodes");
        check(draws.size() == 3 && draws[0].mesh == draws[1].mesh,
              "model nodes must share uploaded geometry while retaining independent transforms");
        check(model.meshes().size() == 2 && draws[0].mesh == &model.meshes()[0] &&
                  draws[2].mesh == &model.meshes()[1],
              "GPU model uploads every mesh and preserves definition mesh indices");
        return capture(device, renderer, frame, camera, current);
    };
    body->pose.play_animation(0, false);
    other_body->pose.play_animation(0, false);
    near(render(instance).center().r, 2, "animated node initially covers the center");
    instance.update_animations(1);
    near(render(instance).center().r, 0.24F, "animated hierarchy leaves the center uncovered");
    near(render(other).center().r, 2, "shared model instance keeps its own pose on the GPU");
    body->pose.play_animation(0, false);
    near(render(instance).center().r, 2, "restarting animation restores rendered geometry");
}

void check_weapon_mount(lc1::scene::SceneModel const &weapon,
                        lc1::scene::SceneModel const &character, std::size_t mount)
{
    auto const hand = character.node_world_matrix(mount)[3];
    auto const rotation =
        glm::mat3{character.world_transform} * glm::mat3_cast(character.pose.node_rotation(mount));
    for (int axis = 0; axis < 3; ++axis) {
        near(weapon.world_transform[3][axis], hand[axis], "weapon follows hand position");
        near(glm::length(glm::vec3{weapon.world_transform[axis]}), 1,
             "mount preserves weapon size");
        for (int row = 0; row < 3; ++row)
            near(weapon.world_transform[axis][row], rotation[axis][row],
                 "weapon follows hand rotation");
    }
}

void save_capture(Capture const &result, char const *path)
{
    std::ofstream image{path, std::ios::binary};
    image << "P6\n" << result.extent.width << ' ' << result.extent.height << "\n255\n";
    for (std::size_t i = 0; i < result.output.size(); i += 4)
        for (int channel = 0; channel < 3; ++channel)
            image.put(static_cast<char>(result.output[i + channel]));
    check(image.good(), "failed to save model capture");
}

void xinyuehu_test(lc1::Device const &device)
{
    lc1::Save const data{std::filesystem::path{__FILE__}.parent_path().parent_path() /
                         "runtime/saves/01"};
    lc1::GameWorld world{data, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device,
                                        "runtime/assets",
                                        world.continent(),
                                        state,
                                        {.exposure = 4, .encoding = lc1::OutputEncoding::Srgb},
                                        lc1::PlayerId{1},
                                        world.dialogs().catalog()};
    presentation.update(0, {});
    auto &npc = *std::ranges::find(state.characters, 11U, &lc1::CharacterSnapshot::keyid);
    auto const &display = presentation.character_model(11);
    lc1::scene::Scene isolated;
    auto const scale =
        world.character(lc1::CharacterId{11}).config().model.transform.value().scale.value();
    auto *model = isolated.add_model(
        {.model = display.model,
         .material = display.material,
         .world_transform =
             glm::scale(glm::mat4{1}, glm::vec3{1 / scale[0], 1 / scale[1], 1 / scale[2]})});
    isolated.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 5},
                                     .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(isolated.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_fov_y(45);
    camera.set_aspect_ratio(4.0F / 3.0F);
    camera.set_position({2.1F, 1.3F, -3.3F});
    camera.look_at({0, 0.85F, 0});
    std::filesystem::create_directories("artifacts");
    for (auto const *name : {"Idle", "Walk", "Run"}) {
        npc.moving = std::string_view{name} != "Idle";
        npc.running = std::string_view{name} == "Run";
        presentation.update(0, {});
        auto playback = display.pose.playback();
        check(playback && display.pose.model().animations()[playback->animation].name == name,
              "Xinyuehu selects configured locomotion clips");
        model->pose.play_animation(playback->animation, true);
        auto const start = isolated.draws();
        isolated.update_animations(std::string_view{name} == "Idle" ? 1.0F : 0.3F);
        auto const animated = isolated.draws();
        glm::vec3 lo{1e9F}, hi{-1e9F};
        for (auto const &draw : animated)
            for (auto const &vertex : *draw.skinned_vertices) {
                auto const p = glm::vec3{draw.model_matrix * glm::vec4{vertex.position, 1}};
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        check(hi.y > 1.5F && hi.y < 2.0F && lo.y > -0.1F,
              "Xinyuehu source-scale skin stays upright with feet near the ground");
        bool changed = false;
        for (std::size_t mesh = 0; mesh < start.size(); ++mesh)
            for (std::size_t v = 0; v < start[mesh].skinned_vertices->size(); ++v)
                changed |= glm::length((*start[mesh].skinned_vertices)[v].position -
                                       (*animated[mesh].skinned_vertices)[v].position) > 0.001F;
        check(changed, "Xinyuehu skeleton deforms visible geometry");
        save_capture(capture(device, renderer, frame, camera, isolated,
                             {.width = 960, .height = 720}, presentation.output()),
                     std::format("artifacts/xinyuehu-{}.ppm", name).c_str());
    }
}

void giantess_test(lc1::Device const &device)
{
    lc1::Save const data{std::filesystem::path{__FILE__}.parent_path().parent_path() /
                         "runtime/saves/01"};
    lc1::GameWorld world{data, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device,
                                        "runtime/assets",
                                        world.continent(),
                                        state,
                                        {.exposure = 4, .encoding = lc1::OutputEncoding::Srgb},
                                        lc1::PlayerId{1},
                                        world.dialogs().catalog()};
    presentation.update(0, {});
    auto const &giant = world.character(lc1::CharacterId{10});
    auto &giant_state = *std::ranges::find(state.characters, 10U, &lc1::CharacterSnapshot::keyid);
    auto const &display = presentation.character_model(giant.id().value);
    check(!display.model->skins().empty(), "giantess retains the imported skin and skeleton");
    auto selected_clip = [&]() -> std::string_view {
        auto const playback = display.pose.playback();
        check(playback.has_value(), "giantess has active animation playback");
        return display.pose.model().animations()[playback->animation].name;
    };
    check(selected_clip() == "Idle", "stationary giantess breathes in idle");
    giant_state.moving = true;
    presentation.update(0, {});
    check(selected_clip() == "Walk", "moving snapshot selects the walk cycle");
    giant_state.running = true;
    presentation.update(0, {});
    check(selected_clip() == "Run", "running snapshot selects the run cycle");
    giant_state.moving = false;
    giant_state.running = false;
    ++giant_state.nod_sequence;
    presentation.update(0, {});
    check(selected_clip() == "Wave", "action snapshot selects the greeting");
    presentation.update(3, {});
    presentation.update(0, {});
    check(selected_clip() == "Idle", "finished greeting returns to idle");
    giant_state.crouch_amount = 0.5F;
    presentation.update(0, {});
    check(selected_clip() == "Crouch", "partial crouch selects the baked pose");
    auto const halfway = display.pose.playback()->time;
    giant_state.crouch_amount = 0.25F;
    presentation.update(0, {});
    check(display.pose.playback()->time < halfway, "release reverses the crouch pose smoothly");
    giant_state.crouch_amount = 1;
    presentation.update(0, {});
    check(selected_clip() == "Crouch", "held Ctrl keeps the full crouch pose");
    giant_state.crouch_amount = 0;
    presentation.update(0, {});
    check(selected_clip() == "Idle", "standing resumes idle without replaying crouch");

    {
        auto const giant = lc1::CharacterId{10};
        auto &giant_character = world.character(giant);
        giant_character.set_proportions(world.continent(),
                                        {.scale = 1.5F, .leg_height_scale = 1.75F});
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const &giant_model = presentation.character_model(giant.value);
        auto const waist = *giant_model.pose.model().find_node("腰");
        auto const head = *giant_model.pose.model().find_node("頭");
        auto const matrices = giant_model.pose.model_matrices();
        auto const waist_height = matrices[waist][3].y;
        auto const head_height = matrices[head][3].y;
        for (int frame = 0; frame < 5; ++frame)
            presentation.update(0, {});
        auto const repeated = giant_model.pose.model_matrices();
        check(std::abs(repeated[waist][3].y - waist_height) < 0.01F &&
                  std::abs(repeated[head][3].y - head_height) < 0.01F,
              "live leg proportions do not accumulate across render frames");
        check(std::abs(glm::length(glm::vec3{giant_model.world_transform[0]}) - 1.5F) < 0.0001F,
              "full body scale reaches the production character instance");
        giant_character.set_proportions(world.continent(), {});
        state = lc1::capture_world(world);
        presentation.update(0, {});
        check(giant_model.pose.model_matrices()[head][3].y < head_height,
              "resetting leg proportions restores the original animated rig");
    }

    {
        auto const original_pose = giant_state.pose;
        auto const &model = presentation.character_model(10);
        auto const shoulder = *model.pose.model().find_node("右腕");
        auto const elbow = *model.pose.model().find_node("右ひじ");
        auto const wrist = *model.pose.model().find_node("右手首");
        auto const tip = *model.pose.model().find_node("右人差指先");
        giant_state.pointing = true;
        for (float yaw : {0.0F, 90.0F, -135.0F}) {
            giant_state.pose.world_transform.rotation.y = yaw;
            for (auto const direction :
                 {glm::vec3{1, 1, -1}, glm::vec3{-1, -2, 1}, glm::vec3{1, 0, 0}}) {
                giant_state.point_direction = glm::normalize(direction);
                presentation.update(0, {});
                auto const matrices = model.pose.model_matrices();
                for (auto const &[from, to] :
                     std::array{std::pair{shoulder, elbow}, std::pair{elbow, wrist},
                                std::pair{wrist, tip}}) {
                    auto const segment = glm::normalize(
                        glm::vec3{model.world_transform * (matrices[to][3] - matrices[from][3])});
                    check(glm::dot(segment, giant_state.point_direction) > 0.999F,
                          "production pointing follows camera yaw and pitch independently of body "
                          "yaw");
                }
            }
        }
        giant_state.pointing = false;
        giant_state.pose = original_pose;
        presentation.update(0, {});
    }

    {
        giant_state.prone_amount = 1;
        presentation.update(0, {});
        auto const &pose = presentation.character_model(10).pose;
        check(pose.playback() &&
                  pose.playback()->animation == *pose.model().find_animatinon("Prone"),
              "production prone state selects the prone animation");
        giant_state.prone_amount = 0;
        presentation.update(0, {});
    }

    // Review the animation at source scale, independent of user-tuned giant size
    // and distance fog. Production presentation above verifies gameplay selection.
    lc1::scene::Scene isolated;
    auto *model = isolated.add_model(
        {.model = display.model,
         .material = display.material,
         .world_transform = glm::scale(
             glm::mat4{1},
             glm::vec3{1.0F / giant.config().model.transform.value().scale.value()[0]})});
    isolated.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                     .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(isolated.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_zfar(150);
    camera.set_fov_y(50);
    camera.set_aspect_ratio(4.0F / 3.0F);
    camera.set_position({22, 12, -40});
    camera.look_at({0, 10, 0});
    std::filesystem::create_directories("artifacts");
    {
        model->pose.play_animation(*model->pose.model().find_animatinon("Prone"), false);
        model->pose.update_animation(0.7F);
        camera.set_position({22, 12, -28});
        camera.look_at({0, 2, 0});
        auto const prone = capture(device, renderer, frame, camera, isolated,
                                   {.width = 960, .height = 720}, presentation.output());
        save_capture(prone, "artifacts/remiel-prone.ppm");
        camera.set_position({22, 12, -40});
        camera.look_at({0, 10, 0});
    }
    {
        auto const clip = *model->pose.model().find_animatinon("Idle");
        model->pose.play_animation(clip);
        lc1::RemielMotion motion{model->pose.model()};
        auto world_transform = model->world_transform;
        motion.update(model->pose, world_transform, 1.0F / 60, false, false);
        auto const joint = *model->pose.model().find_node("左胸");
        auto const rest = model->pose.local_transforms()[joint].translation;
        auto const still = capture(device, renderer, frame, camera, isolated,
                                   {.width = 960, .height = 720}, presentation.output());
        // Move the inertial anchor while holding the render placement fixed, isolating
        // soft tissue deformation from camera and whole-character movement.
        world_transform[3].y += 0.06F;
        motion.restore(model->pose);
        motion.update(model->pose, world_transform, 1.0F / 60, false, false);
        check(glm::length(model->pose.local_transforms()[joint].translation - rest) > 0.01F,
              "real Remiel weighted joint responds to acceleration");
        auto const displaced = capture(device, renderer, frame, camera, isolated,
                                       {.width = 960, .height = 720}, presentation.output());
        std::size_t changed = 0;
        for (std::size_t pixel = 0; pixel < displaced.output.size(); pixel += 4)
            if (displaced.output[pixel] != still.output[pixel] ||
                displaced.output[pixel + 1] != still.output[pixel + 1] ||
                displaced.output[pixel + 2] != still.output[pixel + 2])
                ++changed;
        check(changed > 20, "real Remiel secondary motion reaches rendered skin and shadows");
        save_capture(displaced, "artifacts/remiel-secondary-motion.ppm");
        motion.restore(model->pose);
        motion.update(model->pose, world_transform, 0, false, false, true);
        auto const finger = *model->pose.model().find_node("右中指２");
        check(std::abs(model->pose.local_transforms()[finger].rotation.z) > 0.5F,
              "point gesture independently curls the middle finger");
        auto const pointed = model->pose.model_matrices();
        auto const shoulder = *model->pose.model().find_node("右腕");
        auto const elbow = *model->pose.model().find_node("右ひじ");
        auto const wrist = *model->pose.model().find_node("右手首");
        auto const tip = *model->pose.model().find_node("右人差指先");
        for (auto const &[from, to] : std::array{std::pair{shoulder, elbow},
                                                 std::pair{elbow, wrist}, std::pair{wrist, tip}}) {
            auto const direction = glm::normalize(glm::vec3{pointed[to][3] - pointed[from][3]});
            check(glm::dot(direction, glm::vec3{0, 0, -1}) > 0.999F,
                  "Remiel arm and index point straight ahead in corrected model space");
        }
        auto const pointing = capture(device, renderer, frame, camera, isolated,
                                      {.width = 960, .height = 720}, presentation.output());
        save_capture(pointing, "artifacts/remiel-pointing.ppm");
        motion.restore(model->pose);
        motion.update(model->pose, world_transform, 0, false, false, false);
        check(std::abs(model->pose.local_transforms()[finger].rotation.z) < 0.01F,
              "releasing pointing restores unanimated finger joints");

        // Exercise the actual production layer over locomotion and crouch changes.
        giant_state.moving = true;
        for (int frame_index = 0; frame_index < 60; ++frame_index) {
            giant_state.pose.world_transform.position.x += 0.01F;
            giant_state.crouch_amount = static_cast<float>(frame_index) / 60;
            presentation.update(1.0F / 60, {});
        }
        check(std::isfinite(presentation.character_model(10).pose.model_matrices()[joint][3].y),
              "production Remiel layers remain finite through locomotion and crouching");
        giant_state.moving = false;
        giant_state.crouch_amount = 0;
    }
    for (auto const *name : {"Idle", "Walk", "Run", "Wave", "Crouch", "StandUp"}) {
        auto const clip = *model->pose.model().find_animatinon(name);
        model->pose.play_animation(clip, false);
        isolated.update_animations(0);
        auto const start = capture(device, renderer, frame, camera, isolated,
                                   {.width = 960, .height = 720}, presentation.output());
        isolated.update_animations(model->pose.model().animations()[clip].duration() *
                                   (std::string_view{name} == "Crouch" ? 1.0F : 0.25F));
        auto const animated = capture(device, renderer, frame, camera, isolated,
                                      {.width = 960, .height = 720}, presentation.output());
        std::size_t changed = 0;
        for (std::size_t pixel = 0; pixel < animated.output.size(); pixel += 4)
            if (animated.output[pixel] != start.output[pixel] ||
                animated.output[pixel + 1] != start.output[pixel + 1] ||
                animated.output[pixel + 2] != start.output[pixel + 2])
                ++changed;
        check(changed > 100, std::format("{} visibly deforms the skinned character", name));
        save_capture(start, std::format("artifacts/giantess-{}-start.ppm", name).c_str());
        save_capture(animated, std::format("artifacts/giantess-{}.ppm", name).c_str());
    }
    model->pose.play_animation(*model->pose.model().find_animatinon("Idle"));
    isolated.update_animations(0);
    auto const original = capture(device, renderer, frame, camera, isolated,
                                  {.width = 960, .height = 720}, presentation.output());
    lc1::apply_remiel_leg_height(model->pose, 1.75F);
    model->world_transform *= glm::scale(glm::mat4{1}, glm::vec3{1.25F});
    auto const stretched = capture(device, renderer, frame, camera, isolated,
                                   {.width = 960, .height = 720}, presentation.output());
    check(original.output != stretched.output,
          "live proportions visibly resize the skinned character");
    save_capture(original, "artifacts/giantess-proportions-original.ppm");
    save_capture(stretched, "artifacts/giantess-proportions-stretched.ppm");
    auto giant_preview = presentation.character_preview(lc1::CharacterId{10}, -20);
    auto player_preview = presentation.character_preview(lc1::CharacterId{1}, -20);
    auto const capacity = static_cast<std::uint32_t>(
        std::max(giant_preview.scene.draw_count(), player_preview.scene.draw_count()));
    std::array preview_frames{renderer.make_frame_resources(capacity),
                              renderer.make_frame_resources(capacity)};
    for (int cycle = 0; cycle < 3; ++cycle) {
        for (auto const target : {lc1::CharacterId{10}, lc1::CharacterId{1}}) {
            check(world.transfer_control(lc1::PlayerId{1}, target),
                  "preview regression transfers control");
            state = lc1::capture_world(world);
            presentation.update(0, {.first_person = true});
            auto portrait = presentation.character_preview(target, -20);
            for (auto &slot : preview_frames) {
                double milliseconds = 0;
                auto const image = capture(device, renderer, slot, portrait.camera, portrait.scene,
                                           {.width = 512, .height = 768},
                                           {.exposure = 1.2F,
                                            .encoding = lc1::OutputEncoding::Srgb,
                                            .transparent_background = true},
                                           vk::Format::eR8G8B8A8Srgb, {}, &milliseconds);
                std::cout << "Preview switch character " << target.value << ": " << milliseconds
                          << " ms\n";
                check(image.output[3] == 0, "switched portrait retains transparent background");
            }
        }
    }
}

void player_models_test(lc1::Device const &device)
{
    lc1::Save const data{std::filesystem::path{__FILE__}.parent_path().parent_path() /
                         "runtime/saves/01"};
    auto const &character = data.characters().at(data.player(lc1::PlayerId{1})).model.value();
    auto const weapon_id = data.characters().at(data.player(lc1::PlayerId{1})).main_hand;
    auto const &weapon_config = data.weapons().at(weapon_id).model.value();
    lc1::scene::GpuModel barrel{
        device, lc1::load_configured_model(character, "runtime/assets", lc1::CharacterBody{})};
    lc1::scene::GpuModel sword{
        device, lc1::load_configured_model(weapon_config, "runtime/assets", lc1::CharacterBody{})};
    auto const metal = weapon_config.material.value().material();
    lc1::scene::Scene scene;
    auto *player = scene.add_model({.model = &barrel});
    auto const grip = *barrel.definition().find_node(character.weapon_mount.value());
    auto *weapon = scene.add_model(
        {.model = &sword, .material = &metal, .world_transform = player->node_world_matrix(grip)});
    scene.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                     .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_position({3, 2.5F, -4});
    camera.look_at({0.1F, 1, -0.3F});
    auto render = [&] {
        return capture(device, renderer, frame, camera, scene, {.width = 800, .height = 600});
    };
    player->pose.play_animation(*barrel.definition().find_animatinon(*character.idle_animation));
    auto const rest = render();
    player->pose.play_animation(*barrel.definition().find_animatinon(*character.move_animation));
    player->pose.update_animation(0.35F);
    auto const running = render();
    check(rest.output != running.output, "skinned run visibly changes the imported body");
    auto second_frame =
        renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    auto const other_slot =
        capture(device, renderer, second_frame, camera, scene, {.width = 800, .height = 600});
    check(running.output == other_slot.output, "frame slots render the same skinned pose");
    player->pose.play_animation(*barrel.definition().find_animatinon(*character.idle_animation));
    weapon->pose.play_animation(0, false);
    scene.update_animations(0.28F);
    auto const swing = render();
    std::size_t changed = 0;
    for (std::size_t i = 0; i < rest.output.size(); i += 4)
        if (rest.output[i] != swing.output[i] || rest.output[i + 1] != swing.output[i + 1] ||
            rest.output[i + 2] != swing.output[i + 2])
            ++changed;
    check(changed > 100, "imported weapon swing must visibly change rendered coverage");
    std::filesystem::create_directories("artifacts");
    save_capture(rest, "artifacts/player-weapon-rest.ppm");
    save_capture(running, "artifacts/player-rumble-run.ppm");
    save_capture(swing, "artifacts/player-weapon-swing.ppm");

    // Exercise production YAML -> world snapshot -> presentation-owned models.
    lc1::GameWorld initial{data, "runtime/dialogs/catalog.yaml"};
    auto snapshot = initial.snapshot();
    snapshot.session.players.push_back({73, 3});
    auto &material = snapshot.weapons.front().model.value().material.value();
    material.metallic_roughness_texture = material.base_color_texture.value();
    material.emissive_texture = material.base_color_texture.value();
    auto const slot = std::filesystem::path{"artifacts/player-models-save"};
    lc1::Save::write(slot, snapshot);
    lc1::GameWorld world{lc1::Save{slot}, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    {
        lc1::WorldPresentation presentation{
            device, "runtime/assets",  world.continent(),        state,
            {},     lc1::PlayerId{73}, world.dialogs().catalog()};
        auto &rumble_state = state.characters.front();
        auto const &rumble_pose = presentation.character_model(rumble_state.keyid).pose;
        auto const clip_name = [&]() -> std::string_view {
            check(rumble_pose.playback().has_value(), "Rumble has active animation playback");
            return rumble_pose.model().animations()[rumble_pose.playback()->animation].name;
        };
        rumble_state.moving = true;
        presentation.update(0.1F, {});
        check(clip_name() == "Run_Base", "movement selects Rumble run clip");
        presentation.update(0.1F, {});
        check(clip_name() == "Run_Base", "rendering the same moving snapshot keeps the run clip");
        rumble_state.moving = false;
        presentation.update(0.1F, {});
        check(clip_name() == "Idle1_Base", "stopping returns Rumble to idle");
        ++rumble_state.attack_sequence;
        rumble_state.attack_progress = 0;
        presentation.update(0.1F, {});
        check(clip_name() == "Rumble_Skin03_Attack1.anm",
              "accepted attack animates the Rumble body");
        rumble_state.attack_progress = 1;
        presentation.update(0, {});
        check(clip_name() == "Idle1_Base", "finished body action returns to idle");
        rumble_state.dead = true;
        rumble_state.reaction_time = 0;
        presentation.update(0.1F, {});
        check(clip_name() == "Death", "death selects authored Rumble animation");
        presentation.update(0.1F, {});
        check(rumble_pose.playback()->time > 0.19, "death playback is not restarted each frame");
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const grass_capacity = presentation.object_capacity();
        presentation.set_grass_density(4);
        auto const sparse_draws = presentation.scene().draws().size();
        presentation.set_grass_density(0);
        auto const bare_draws = presentation.scene().draws().size();
        presentation.set_grass_density(8);
        check(presentation.grass_density() == 8 && bare_draws < sparse_draws &&
                  sparse_draws < presentation.scene().draws().size(),
              "grass density changes visible grass batches");
        check(presentation.object_capacity() == grass_capacity,
              "grass density changes preserve frame resource capacity");
        presentation.set_grass_density(4);
        auto const observed_eye = glm::vec3{presentation.observer_eye_transform()[3]};
        auto const &observer = world.player(lc1::PlayerId{73});
        auto const &observer_model = presentation.character_model(observer.config().keyid);
        auto const &observer_config = observer.config().model;
        auto const expected_eye =
            glm::vec3{(observer_model.node_world_matrix(
                           *observer_model.pose.model().find_node(observer_config.eyes.value())) *
                       observer_config.eyes_offset.value().transform().matrix())[3]};
        check(glm::distance(observed_eye, expected_eye) < 0.001F,
              "the observer camera mount belongs to the explicitly bound second player");
        auto const *equipped =
            presentation.weapon_model(world.player(lc1::PlayerId{1}).config().keyid);
        check(equipped, "presentation owns YAML-created weapon models");
        auto const &pbr = *equipped->material;
        check(pbr.base_color.texture && pbr.metallic_roughness.texture && pbr.emissive.texture,
              "YAML material loads external textures");
        check(pbr.base_color.texture->color_space() == lc1::TextureColorSpace::Srgb &&
                  pbr.metallic_roughness.texture->color_space() == lc1::TextureColorSpace::Linear,
              "texture cache distinguishes color and data uses of the same image");
        for (auto *bearer : world.characters())
            bearer->set_body_yaw(static_cast<float>(bearer->config().keyid) * 30);
        lc1::CharacterIntent swing_intent;
        swing_intent.swing_weapon = true;
        for (auto *bearer : world.characters()) {
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            auto const *weapon = bearer->config().main_hand;
            if (!weapon)
                continue;
            state = lc1::capture_world(world);
            presentation.update(0, {});
            auto const &pose = presentation.weapon_model(bearer->config().keyid)->pose;
            auto const &body = presentation.character_model(bearer->config().keyid).pose;
            auto const timed = bearer->timed_animation();
            auto const animation = timed ? body.model().find_animatinon(
                                               bearer->config().model.animation_name(timed->clip))
                                         : std::nullopt;
            if (animation) {
                check(body.playback() && body.playback()->animation == *animation,
                      "body plays the configured clip requested by the simulation");
                continue;
            }
            check(pose.playback() && pose.playback()->time == 0,
                  "accepted attack snapshot starts player and NPC weapon animations");
            presentation.update(0.1F, {});
            check(pose.playback()->time == 0,
                  "rendering the same attack snapshot preserves weapon phase");
            apply_character_intent(*bearer, 0.1F, world.continent(), {});
            state = lc1::capture_world(world);
            presentation.update(0, {});
            auto const clip_duration =
                pose.model().animations()[pose.playback()->animation].duration();
            auto const phase = bearer->attack_progress();
            check(phase > 0 && phase < 1,
                  "the simulation advances the swing after an empty intent");
            near(pose.playback()->time, phase * clip_duration,
                 "weapon follows the advancing attack phase");
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            state = lc1::capture_world(world);
            presentation.update(0, {});
            near(pose.playback()->time, phase * clip_duration,
                 "continuous swing requests cannot restart an attack during cooldown");
            auto const recovery =
                std::max({lc1::combat::cooldown, bearer->config().attack_animation_duration,
                          weapon->property().attack_duration});
            apply_character_intent(*bearer, recovery, world.continent(), {});
            auto const sequence = bearer->attack_sequence();
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            state = lc1::capture_world(world);
            presentation.update(0, {});
            check(bearer->attack_sequence() == sequence + 1 && pose.playback()->time == 0,
                  "after recovery an accepted swing starts its weapon animation at zero");
            lc1::DemoAiCharacterController ai{
                world.dialogs(),
                [&world](lc1::CharacterId id) -> lc1::Character & { return world.character(id); },
                std::array{bearer}, std::vector<lc1::Waypoint>{{.position = bearer->position()}}};
            ai.possess(*bearer);
            for (int frame = 0; frame < 10; ++frame) {
                auto const request = ai.decide(0.02F);
                check(request.swing_weapon, "nearby AI keeps requesting swings while stationary");
                apply_character_intent(*bearer, 0.02F, world.continent(), request);
                state = lc1::capture_world(world);
                presentation.update(0.02F, {});
            }
            check(bearer->attack_progress() > phase, "repeated AI requests let the swing progress");
            near(pose.playback()->time, bearer->attack_progress() * clip_duration,
                 "AI weapon follows the advancing attack phase");
            apply_character_intent(*bearer, recovery, world.continent(), {});
        }
        apply_character_intent(world.player(lc1::PlayerId{1}), 0, world.continent(), {.nod = true});
        state = lc1::capture_world(world);
        presentation.update(0.28F, {});
        auto const &remote_nod =
            presentation.character_model(world.player(lc1::PlayerId{1}).config().keyid).pose;
        check(remote_nod.playback() && remote_nod.playback()->time > 0.27F,
              "another player's nod sequence starts and advances its character animation");
        std::vector<lc1::scene::SceneModel const *> weapon_models;
        for (auto const *bearer : world.characters()) {
            auto const *weapon = bearer->config().main_hand;
            if (!weapon)
                continue;
            auto const *model = presentation.weapon_model(bearer->config().keyid);
            check(model && !std::ranges::contains(weapon_models, model),
                  "each player's or NPC's equipped weapon has its own scene instance");
            check(bearer->timed_animation() ||
                      (model->pose.playback() && model->pose.playback()->time > 0.27F),
                  "player and NPC weapon swings advance through character intent");
            weapon_models.push_back(model);
            auto const mount = *presentation.character_model(bearer->config().keyid)
                                    .model->definition()
                                    .find_node(bearer->config().model.weapon_mount.value());
            check_weapon_mount(*model, presentation.character_model(bearer->config().keyid), mount);
        }
        check(weapon_models.size() == 4, "default player and all three armed NPCs display weapons");
        check(weapon_models[1]->model == weapon_models[2]->model,
              "NPC weapons share GPU resources while retaining independent scene instances");
        check(equipped->pose.playback()->time > 0.27F, "configured action animation advances");
        auto configured_frame = renderer.make_frame_resources(presentation.object_capacity());
        for (auto const *bearer : world.characters()) {
            if (bearer == &world.player(lc1::PlayerId{1}))
                continue;
            auto const *weapon = bearer->config().main_hand;
            if (!weapon)
                continue;
            lc1::scene::Scene isolated;
            isolated.add_model(presentation.character_model(bearer->config().keyid));
            isolated.add_light(lc1::scene::to_light(
                lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                             .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
            camera.set_position(bearer->position() + glm::vec3{3, 2.5F, -4});
            camera.look_at(bearer->position() + glm::vec3{0.1F, 1, -0.3F});
            auto const unarmed = capture(device, renderer, configured_frame, camera, isolated,
                                         {.width = 800, .height = 600});
            isolated.add_model(*presentation.weapon_model(bearer->config().keyid));
            auto const armed = capture(device, renderer, configured_frame, camera, isolated,
                                       {.width = 800, .height = 600});
            std::size_t changed = 0;
            for (std::size_t pixel = 0; pixel < armed.output.size(); pixel += 4)
                if (armed.output[pixel] != unarmed.output[pixel] ||
                    armed.output[pixel + 1] != unarmed.output[pixel + 1] ||
                    armed.output[pixel + 2] != unarmed.output[pixel + 2])
                    ++changed;
            check(changed > 100, std::format("character {} weapon {} changes only {} pixels",
                                             bearer->id().value, weapon->keyid(), changed));
            save_capture(
                armed,
                std::format("artifacts/character-{}-weapon.ppm", bearer->config().keyid).c_str());
        }
        auto &victim = world.character(lc1::CharacterId{2});
        victim.set_controller(nullptr);
        victim.update(0.7F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        camera.set_position(victim.position() + glm::vec3{3, 2.5F, -4});
        camera.look_at(victim.position() + glm::vec3{0, 0.8F, -0.4F});
        auto capture_victim = [&] {
            lc1::scene::Scene isolated;
            isolated.add_model(presentation.character_model(victim.id().value));
            if (auto const *weapon = presentation.weapon_model(victim.id().value))
                isolated.add_model(*weapon);
            isolated.add_light(lc1::scene::to_light(
                lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                             .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
            return capture(device, renderer, configured_frame, camera, isolated,
                           {.width = 800, .height = 600});
        };
        auto const standing = capture_victim();
        save_capture(standing, "artifacts/combat-standing.ppm");
        victim.take_damage(10);
        victim.update(0.15F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const recoil = capture_victim();
        save_capture(recoil, "artifacts/combat-hit.ppm");
        std::size_t reaction_pixels = 0;
        for (std::size_t pixel = 0; pixel < recoil.output.size(); pixel += 4)
            if (recoil.output[pixel] != standing.output[pixel] ||
                recoil.output[pixel + 1] != standing.output[pixel + 1] ||
                recoil.output[pixel + 2] != standing.output[pixel + 2])
                ++reaction_pixels;
        check(reaction_pixels > 100, "production hit state visibly animates the character");
        victim.take_damage(victim.config().max_health());
        victim.update(0.3F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        save_capture(capture_victim(), "artifacts/combat-falling.ppm");
        victim.update(0.3F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const corpse = capture_victim();
        save_capture(corpse, "artifacts/combat-dead.ppm");
        reaction_pixels = 0;
        for (std::size_t pixel = 0; pixel < corpse.output.size(); pixel += 4)
            if (corpse.output[pixel] != standing.output[pixel] ||
                corpse.output[pixel + 1] != standing.output[pixel + 1] ||
                corpse.output[pixel + 2] != standing.output[pixel + 2])
                ++reaction_pixels;
        check(reaction_pixels > 100, "production death state visibly leaves a fallen character");
        auto const &fallen = presentation.character_model(victim.id().value);
        auto const transform = fallen.world_transform;
        auto const &definition = fallen.pose.model();
        auto const death = definition.find_animatinon(
            victim.config().model.animation_name(lc1::CharacterAnimation::Death));
        if (death) {
            auto const duration = definition.animations()[*death].duration();
            presentation.update(duration + 1, {});
            auto const playback = fallen.pose.playback();
            check(playback && playback->animation == *death && !playback->looping &&
                      playback->time == duration,
                  "the death animation ends on its final frame");
        }
        else
            check(!fallen.pose.playback(), "procedural death stops idle and nod animations");
        auto const pose = fallen.pose.model_matrices();
        presentation.update(1, {});
        check(transform == fallen.world_transform && pose == fallen.pose.model_matrices(),
              "the fallen character holds its final pose");
        camera.set_position(world.player(lc1::PlayerId{1}).position() + glm::vec3{3, 2.5F, -4});
        camera.look_at(world.player(lc1::PlayerId{1}).position() + glm::vec3{0.1F, 1, -0.3F});
        capture(device, renderer, configured_frame, camera, presentation.scene(),
                {.width = 800, .height = 600});
        device.wait_idle();
    }
    for (auto const name :
         {"factions", "equipments", "weapons", "parties", "characters", "session", "continent"})
        std::filesystem::remove(slot / (std::string{name} + ".yaml"));
    std::filesystem::remove(slot);
}

void particle_render_test(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    std::array frames{renderer.make_frame_resources(1), renderer.make_frame_resources(1)};
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 2});
    camera.set_aspect_ratio(1);
    lc1::scene::Scene scene;
    scene.set_particles(
        {{.position = {0, 0, 0}, .size = {1, 1}, .radiance = {2, 0, 0}, .opacity = 0.5F}});
    auto const single = capture(device, renderer, frames[0], camera, scene);
    near(single.center().r, 1.12F, "transparent flame blends with the background", 0.025F);
    near(single.center().g, 0.21F, "alpha preserves the background green", 0.025F);
    near(single.center().b, 0.32F, "alpha preserves the background blue", 0.025F);
    scene.set_particles(
        {{.position = {0, 0, 0.3F}, .size = {1, 1}, .radiance = {0, 2, 0}, .opacity = 0.5F},
         {.position = {0, 0, 0}, .size = {1, 1}, .radiance = {2, 0, 0}, .opacity = 0.5F}});
    auto const ordered = capture(device, renderer, frames[0], camera, scene);
    near(ordered.center().r, 0.56F, "back particle remains visible through front particle", 0.03F);
    near(ordered.center().g, 1.105F, "front particle is composed last", 0.03F);
    auto reversed =
        std::vector<lc1::scene::Particle>{scene.particles().begin(), scene.particles().end()};
    std::ranges::reverse(reversed);
    scene.set_particles(std::move(reversed));
    auto const reordered = capture(device, renderer, frames[1], camera, scene);
    near(reordered.center().r, ordered.center().r,
         "particle sorting is independent of insertion order");
    // An opaque receiver in front must hide the particles even though particles do not write depth.
    std::array const vertices{lc1::Vertex{.position = {-2, -2, 0.5F}, .normal = {0, 0, 1}},
                              lc1::Vertex{.position = {2, -2, 0.5F}, .normal = {0, 0, 1}},
                              lc1::Vertex{.position = {2, 2, 0.5F}, .normal = {0, 0, 1}},
                              lc1::Vertex{.position = {-2, 2, 0.5F}, .normal = {0, 0, 1}}};
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel blocker{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                              std::span<std::uint32_t const>{indices}}};
    lc1::MaterialInfo dark{};
    auto *placement = scene.add_model({.model = &blocker, .material = &dark});
    near(capture(device, renderer, frames[0], camera, scene).center().r, 0,
         "opaque geometry occludes transparent particles");
    scene.remove_model(placement);
    scene.set_particles({{.size = {0.12F, 0.12F}, .radiance = {30, 8, 1}, .opacity = 1}});
    auto const no_bloom = capture(device, renderer, frames[0], camera, scene);
    auto const bloom = capture(device, renderer, frames[1], camera, scene,
                               {.width = 65, .height = 65}, {.bloom_strength = 0.3F});
    std::size_t halo_pixels = 0;
    for (std::size_t pixel = 0; pixel < bloom.hdr.size(); ++pixel) {
        near(bloom.hdr[pixel].r, no_bloom.hdr[pixel].r, "Bloom preserves linear HDR source");
        if (bloom.output[pixel * 4] > no_bloom.output[pixel * 4] + 2 &&
            no_bloom.hdr[pixel].r < 0.3F)
            ++halo_pixels;
    }
    check(halo_pixels > 10, "Bloom spreads HDR highlights onto neighboring pixels");
    capture(device, renderer, frames[1], camera, scene, {.width = 17, .height = 19},
            {.bloom_strength = 0.3F});
    capture(device, renderer, frames[1], camera, scene, {.width = 1, .height = 1},
            {.bloom_strength = 0.3F});
    auto const restored = capture(device, renderer, frames[1], camera, scene);
    near(restored.center().r, no_bloom.center().r, "Bloom can be disabled after frame-slot resize");
    device.wait_idle();
}

void inventory_preview_test(lc1::Device const &device, lc1::VulkanLoader const &loader,
                            lc1::Instance const &instance, lc1::Window const &window)
{
    lc1::GameWorld world{lc1::Save{"runtime/saves/01"}, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device, "runtime/assets", world.continent(),        state,
                                        {},     lc1::PlayerId{1}, world.dialogs().catalog()};
    presentation.update(0.1F, {.first_person = true});
    auto const id = state.players.at(lc1::PlayerId{1}).character_id;
    lc1::PlayerView player_view{world.continent(), state.character(id).pose.position()};
    auto preview = presentation.character_preview(id, -20);
    auto &preview_scene = preview.scene;
    check(std::ranges::none_of(preview_scene.draws(),
                               [](auto const &draw) { return draw.view_index_count.has_value(); }),
          "inventory restores the head and helmet hidden in first person");
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    std::array frames{
        renderer.make_frame_resources(static_cast<std::uint32_t>(preview_scene.draw_count())),
        renderer.make_frame_resources(static_cast<std::uint32_t>(preview_scene.draw_count()))};
    lc1::GpuImage portrait{device,
                           vk::Format::eR8G8B8A8Unorm,
                           vk::Extent2D{512, 768},
                           1,
                           vk::SampleCountFlagBits::e1,
                           vk::ImageUsageFlagBits::eColorAttachment |
                               vk::ImageUsageFlagBits::eSampled,
                           vk::ImageAspectFlagBits::eColor};
    lc1::Renderer portrait_renderer{
        device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto portrait_frame = portrait_renderer.make_frame_resources(
        static_cast<std::uint32_t>(preview_scene.draw_count()));
    auto camera = preview.camera;
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &commands) {
        portrait.transition_layout(commands.raii(), vk::ImageLayout::eUndefined,
                                   vk::ImageLayout::eColorAttachmentOptimal,
                                   vk::PipelineStageFlagBits2::eNone, {},
                                   vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                   vk::AccessFlagBits2::eColorAttachmentWrite);
        portrait_renderer.record(commands, portrait_frame, {&portrait.view(), portrait.extent()},
                                 preview_scene, camera,
                                 {.exposure = 1.2F,
                                  .encoding = lc1::OutputEncoding::Srgb,
                                  .transparent_background = true});
        portrait.transition_layout(commands.raii(), vk::ImageLayout::eColorAttachmentOptimal,
                                   vk::ImageLayout::eShaderReadOnlyOptimal,
                                   vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                   vk::AccessFlagBits2::eColorAttachmentWrite,
                                   vk::PipelineStageFlagBits2::eFragmentShader,
                                   vk::AccessFlagBits2::eShaderSampledRead);
    });

    for (auto const *resource : lc1::game::resources) {
        auto item = presentation.item_preview(resource->keyid, -20);
        auto item_frame =
            renderer.make_frame_resources(static_cast<std::uint32_t>(item.scene.draw_count()));
        auto const image = capture(device, renderer, item_frame, item.camera, item.scene,
                                   {.width = 128, .height = 192},
                                   {.exposure = 1.2F,
                                    .encoding = lc1::OutputEncoding::Srgb,
                                    .transparent_background = true});
        check(image.output[3] == 0, "item preview background is transparent");
        bool visible = false;
        for (std::size_t pixel = 3; pixel < image.output.size(); pixel += 4)
            visible |= image.output[pixel] == 255;
        check(visible, "every catalog item has visible 3D geometry");
    }

    struct ImGuiLifetime {
        ImGuiLifetime() { ImGui::CreateContext(); }

        ~ImGuiLifetime()
        {
            if (ImGui::GetIO().BackendRendererUserData)
                ImGui_ImplVulkan_Shutdown();
            ImGui::DestroyContext();
        }
    } imgui;

    struct Functions {
        PFN_vkGetInstanceProcAddr get;
        VkInstance instance;
    } functions{loader.raii().getDispatcher()->vkGetInstanceProcAddr, instance.handle()};

    check(ImGui_ImplVulkan_LoadFunctions(
              vk::ApiVersion14,
              [](char const *name, void *data) -> PFN_vkVoidFunction {
                  auto const &functions = *static_cast<Functions const *>(data);
                  return functions.get(functions.instance, name);
              },
              &functions),
          "load inventory UI Vulkan functions");
    VkFormat const format = VK_FORMAT_R8G8B8A8_UNORM;
    ImGui_ImplVulkan_InitInfo backend{};
    backend.ApiVersion = vk::ApiVersion14;
    backend.Instance = instance.handle();
    backend.PhysicalDevice = *device.raii_physical();
    backend.Device = *device.raii();
    backend.QueueFamily = device.queue_family();
    backend.Queue = *device.raii_queue();
    backend.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
    backend.MinImageCount = backend.ImageCount = 2;
    backend.UseDynamicRendering = true;
    backend.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    backend.PipelineInfoMain.PipelineRenderingCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        nullptr,
        0,
        1,
        &format,
        VK_FORMAT_UNDEFINED,
        VK_FORMAT_UNDEFINED};
    check(ImGui_ImplVulkan_Init(&backend), "initialize inventory UI renderer");
    auto const texture = std::bit_cast<std::uint64_t>(
        ImGui_ImplVulkan_AddTexture(*portrait.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
    lc1::GameUi ui{{}};
    presentation.set_volume(0);
    lc1::MusicBrowser music{presentation.audio_context()};
    ui.start_game();
    ui.toggle_player_info();
    auto &io = ImGui::GetIO();
    io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
    check(io.Fonts->AddFontFromFileTTF("runtime/assets/fonts/SourceHanSansCN-Regular.otf", 13.0F) !=
              nullptr,
          "inventory uses the same Chinese-capable font as the application");
    io.IniFilename = nullptr;
    io.DisplaySize = {1280, 900};
    io.DeltaTime = 1.0F / 30.0F;
    lc1::scene::Scene backdrop;
    backdrop.set_sky(lc1::scene::Sky{.color = {0.01F, 0.015F, 0.02F}});
    std::filesystem::create_directories("artifacts");
    for (int frame = 0; frame < 24; ++frame) {
        if (frame == 1) {
            io.AddMousePosEvent(180, 740);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        }
        if (frame == 2) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            io.AddMousePosEvent(1000, 850);
        }
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        ui.update({.world = state,
                   .player_id = lc1::PlayerId{1},
                   .presentation = presentation,
                   .player_view = player_view,
                   .window = window,
                   .music = music,
                   .saves = {},
                   .current_save = "01",
                   .character_preview_texture = texture});
        auto const request = *ui.character_preview();
        auto current =
            request.resource
                ? presentation.item_preview(*request.resource, request.yaw, request.zoom)
                : presentation.character_preview(request.character, request.yaw, request.zoom);
        lc1::one_time_submit(device, [&](lc1::CommandBuffer &commands) {
            portrait.transition_layout(commands.raii(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite);
            portrait_renderer.record(commands, portrait_frame,
                                     {&portrait.view(), portrait.extent()}, current.scene,
                                     current.camera,
                                     {.exposure = 1.2F,
                                      .encoding = lc1::OutputEncoding::Srgb,
                                      .transparent_background = true});
            portrait.transition_layout(commands.raii(), vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead);
        });
        ImGui::Render();
        check(ui.character_preview().has_value(),
              "open inventory requests a real character preview");
        auto const image = capture(
            device, renderer, frames[frame % 2], camera, backdrop, {.width = 1280, .height = 900},
            {}, vk::Format::eR8G8B8A8Unorm, {}, nullptr,
            [&](lc1::CommandBuffer &commands, lc1::GpuImage const &target) {
                vk::MemoryBarrier2 const barrier{
                    .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                    .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                                     vk::AccessFlagBits2::eColorAttachmentWrite};
                commands.raii().pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
                vk::RenderingAttachmentInfo const color{
                    .imageView = *target.view(),
                    .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                    .loadOp = vk::AttachmentLoadOp::eLoad,
                    .storeOp = vk::AttachmentStoreOp::eStore};
                vk::RenderingInfo rendering{.renderArea = {{0, 0}, target.extent()},
                                            .layerCount = 1};
                rendering.setColorAttachments(color);
                commands.raii().beginRendering(rendering);
                ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), *commands.raii());
                commands.raii().endRendering();
            });
        if (frame == 23) {
            std::ofstream file{"artifacts/inventory.ppm", std::ios::binary};
            file << "P6\n1280 900\n255\n";
            for (std::size_t pixel = 0; pixel < image.output.size(); pixel += 4)
                for (int channel = 0; channel < 3; ++channel)
                    file.put(static_cast<char>(image.output[pixel + channel]));
            check(file.good(), "inventory screenshot saved");
        }
    }
    device.wait_idle();
}

void first_person_test(lc1::Device const &device)
{
    lc1::GameWorld world{lc1::Save{"runtime/saves/01"}, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device, "runtime/assets", world.continent(),        state,
                                        {},     lc1::PlayerId{1}, world.dialogs().catalog()};
    auto const capacity = presentation.object_capacity();
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e4};
    std::array frames{renderer.make_frame_resources(capacity),
                      renderer.make_frame_resources(capacity)};
    std::filesystem::create_directories("artifacts");
    for (auto const &actor : state.characters) {
        state.players.at(lc1::PlayerId{1}).character_id = lc1::CharacterId{actor.keyid};
        presentation.update(0, {});
        auto const complete = presentation.scene().draws();
        presentation.update(0, {.first_person = true});
        auto const concealed = presentation.scene().draws();
        check(complete.size() == concealed.size() && presentation.object_capacity() == capacity,
              "first person retains complete scene and frame capacity");
        lc1::scene::Scene observer;
        observer.add_model(presentation.character_model(actor.keyid));
        auto const body = observer.draws();
        auto const masked = [](auto const &draw) { return draw.view_index_count.has_value(); };
        auto const hidden = [](auto const &draw) { return draw.view_index_count == 0; };
        auto const head = actor.equipment.find(lc1::EquipmentType::Head);
        int const helmet =
            head != actor.equipment.end() && head->second == lc1::game::iron_helmet.keyid;
        for (auto const &draw : concealed) {
            if (masked(draw))
                check(draw.casts_shadow,
                      "view-hidden geometry still casts shadows and contributes to GI");
        }
        check(std::ranges::any_of(body,
                                  [](auto const &draw) {
                                      return draw.view_index_count &&
                                             *draw.view_index_count <
                                                 draw.mesh->triangle_count() * 3;
                                  }) &&
                  !std::ranges::all_of(body, hidden),
              "each imported character hides head triangles and retains body triangles");
        check(std::ranges::count_if(concealed, masked) ==
                      std::ranges::count_if(body, masked) + helmet &&
                  std::ranges::count_if(concealed, hidden) ==
                      std::ranges::count_if(body, hidden) + helmet,
              "only the observer's head geometry and equipped helmet are masked");
        lc1::scene::FpsCamera camera;
        camera.set_zfar(12800);
        camera.set_aspect_ratio(4.0F / 3.0F);
        auto const eye = presentation.observer_eye_transform();
        auto const position = glm::vec3{eye[3]};
        camera.set_position(position);
        camera.look_at(position + glm::normalize(glm::vec3{eye * glm::vec4{0, 0, -1, 0}}));
        auto const image =
            capture(device, renderer, frames[actor.keyid % 2], camera, presentation.scene(),
                    {.width = 800, .height = 600}, presentation.output());
        std::ofstream file{std::format("artifacts/first-person-{}.ppm", actor.keyid),
                           std::ios::binary};
        file << "P6\n800 600\n255\n";
        for (std::size_t pixel = 0; pixel < image.output.size(); pixel += 4)
            for (int channel = 0; channel < 3; ++channel)
                file.put(static_cast<char>(image.output[pixel + channel]));
        check(file.good(), "first-person capture saved");
        presentation.update(0, {});
        check(std::ranges::none_of(
                  presentation.scene().draws(),
                  [](auto const &draw) { return draw.view_index_count.has_value(); }),
              "third person restores all meshes and the observer helmet");
    }
    device.wait_idle();
}

void torch_test(lc1::Device const &device)
{
    lc1::GameWorld world{lc1::Save{"runtime/saves/01"}, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device, "runtime/assets", world.continent(),        state,
                                        {},     lc1::PlayerId{1}, world.dialogs().catalog()};
    presentation.update(0, {});
    auto const capacity = presentation.object_capacity();
    auto const unlit_draws = presentation.scene().draws().size();
    auto const unlit_lights = presentation.scene().lights().size();
    auto const ambient_particles = presentation.scene().particles().size();
    auto &player = state.characters.front();
    auto const original = player.main_hand;
    player.main_hand = lc1::game::torch.keyid;
    presentation.update(0, {});
    check(presentation.object_capacity() == capacity &&
              presentation.scene().draws().size() == unlit_draws &&
              presentation.scene().particles().size() == ambient_particles,
          "equipping a torch preserves mesh capacity and waits for elapsed emission time");
    check(presentation.scene().lights().size() == unlit_lights + 1,
          "equipped torch enables its bearer light");
    auto const lights = presentation.scene().lights();
    auto const torch_light = *std::ranges::find_if(
        lights, [](auto const &light) { return light.type == 3 && light.radius == 0.08F; });
    check(torch_light.color.r > torch_light.color.g && torch_light.color.g > torch_light.color.b,
          "torch emits warm omnidirectional light");
    presentation.update(0.13F, {});
    check(presentation.scene().particles().size() > ambient_particles,
          "torch emits small particles as time advances");
    auto const moved_lights = presentation.scene().lights();
    auto const moved = *std::ranges::find_if(
        moved_lights, [](auto const &light) { return light.type == 3 && light.radius == 0.08F; });
    check(moved.intensity != torch_light.intensity, "torch intensity flickers continuously");
    presentation.update(0.4F, {});
    check(std::ranges::any_of(presentation.scene().particles(),
                              [](auto const &particle) { return particle.spark; }),
          "torch emits occasional sparks");
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(capacity);
    lc1::scene::FpsCamera camera;
    camera.set_position(player.pose.position() + glm::vec3{2, 2, -3});
    camera.look_at(player.pose.position() + glm::vec3{0, 1.3F, 0});
    auto const image = capture(device, renderer, frame, camera, presentation.scene(),
                               {.width = 800, .height = 600}, presentation.output());
    std::filesystem::create_directories("artifacts");
    std::ofstream file{"artifacts/torch.ppm", std::ios::binary};
    file << "P6\n800 600\n255\n";
    for (std::size_t pixel = 0; pixel < image.output.size(); pixel += 4)
        for (int channel = 0; channel < 3; ++channel)
            file.put(static_cast<char>(image.output[pixel + channel]));
    check(file.good(), "torch capture saved");
    auto const burning_particles = presentation.scene().particles().size();
    player.dead = true;
    presentation.update(0, {});
    check(presentation.scene().lights().size() == unlit_lights &&
              presentation.scene().draws().size() == unlit_draws,
          "death extinguishes both flame and light");
    auto const extinguished_particles = presentation.scene().particles().size();
    check(extinguished_particles < burning_particles,
          "death removes the bearer flame at the current furnace time");
    player.dead = false;
    player.main_hand = original;
    presentation.update(0, {});
    check(presentation.scene().lights().size() == unlit_lights &&
              presentation.scene().draws().size() == unlit_draws,
          "switching away from the torch extinguishes it");
    check(presentation.scene().particles().size() == extinguished_particles,
          "ambient furnace particles persist unchanged without elapsed time");
    player.main_hand = lc1::game::flashlight.keyid;
    player.flashlight_on = true;
    presentation.update(0, {});
    auto const flashlight_lights = presentation.scene().lights();
    check(std::ranges::any_of(
              flashlight_lights,
              [](auto const &light) { return light.type == 2 && light.intensity == 64; }),
          "switching to flashlight restores spotlight parameters on the shared light");
    device.wait_idle();
}

void fog_test(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    std::array frames{renderer.make_frame_resources(1), renderer.make_frame_resources(1)};
    std::array const vertices{
        lc1::Vertex{.position = {-500, -500, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {500, -500, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {500, 500, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-500, 500, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel mesh{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                           std::span<std::uint32_t const>{indices}}};
    lc1::MaterialInfo material{.parameters = {.emissive_factor = {2, 0, 0}}};
    lc1::scene::Scene scene;
    auto *model = scene.add_model({.model = &mesh, .material = &material});
    lc1::scene::FpsCamera camera;
    camera.set_zfar(6000);
    auto const render = [&](float distance, std::size_t slot) {
        camera.set_position({0, 0, distance});
        return capture(device, renderer, frames[slot], camera, scene);
    };
    scene.set_fog(
        lc1::scene::DistanceFog{.radiance = {0.1F, 0.2F, 0.3F}, .start = 1500, .end = 3500});
    near(render(1000, 0).center().r, 2, "near geometry retains its full radiance");
    auto const middle = render(2500, 1).center();
    near(middle.r, 1.05F, "middle-distance geometry mixes fog in linear HDR");
    near(middle.g, 0.1F, "fog adds its own radiance before tone mapping");
    auto const far = render(4500, 0);
    for (int channel = 0; channel < 3; ++channel) {
        float const expected = scene.fog()->radiance[channel];
        near(far.center()[channel], expected, "far geometry converges to the fog color");
        near(far.hdr.front()[channel], glm::vec3{0.24F, 0.42F, 0.64F}[channel],
             "surface fog preserves the sky for a separate cloud layer");
    }
    model->visible = false;
    scene.set_particles(
        {{.position = {0, 0, 0}, .size = {500, 500}, .radiance = {2, 0, 0}, .opacity = 1}});
    auto const particle = render(4500, 1).center();
    near(particle.r, 0.1F, "distant particles do not shine through fog");
    near(particle.b, 0.3F, "distant particles share the geometry fog color");
    scene.set_particles({});
    model->visible = true;
    scene.set_fog(std::nullopt);
    near(render(4500, 0).center().r, 2, "turning fog off clears the previous frame setting");
    device.wait_idle();
}

void village_test(lc1::Device const &device)
{
    auto const save_template =
        std::filesystem::path{__FILE__}.parent_path().parent_path() / "runtime/saves/01";
    lc1::GameWorld world{lc1::Save{save_template}, "runtime/dialogs/catalog.yaml"};
    auto state = lc1::capture_world(world);
    auto &player = state.characters.front();
    player.pose.world_transform.position = {-5, 0, 103};
    auto const villager = std::ranges::find(state.characters, 12, &lc1::CharacterSnapshot::keyid);
    check(villager != state.characters.end(), "the seed save includes the villager");
    auto const other = std::ranges::find(state.characters, 5, &lc1::CharacterSnapshot::keyid);
    check(other != state.characters.end(), "the seed save includes a second NPC for overrides");
    auto &override_character = *other;
    override_character.model = villager->model;
    override_character.model.animation_bindings.value() = {{"Idle", "Idle"}, {"Walk", "Walk"}};
    override_character.timed_animation = lc1::TimedCharacterAnimation{};
    override_character.model.material.value().base_color_texture =
        std::string{"textures/prototype-white.png"};
    lc1::WorldPresentation presentation{
        device,
        "runtime/assets",
        world.continent(),
        state,
        {.exposure = 2, .bloom_strength = 0.08F, .encoding = lc1::OutputEncoding::Srgb},
        lc1::PlayerId{1},
        world.dialogs().catalog()};
    presentation.update(0.2F, {});
    check(!presentation.scene().particles().empty(), "smithy furnace burns without a held torch");
    override_character.timed_animation =
        lc1::TimedCharacterAnimation{lc1::CharacterAnimation::SprintStart};
    override_character.moving = true;
    override_character.running = true;
    presentation.update(0.2F, {});
    auto const &sparse_pose = presentation.character_model(override_character.keyid).pose;
    auto const sparse_playback = sparse_pose.playback();
    check(sparse_playback && sparse_playback->looping &&
              sparse_pose.model().animations()[sparse_playback->animation].name == "Walk",
          "a character without a sprint or transition binding falls back to its walk loop");
    auto const &villager_pose = presentation.character_model(villager->keyid).pose;
    for (std::size_t index = 0; index < lc1::character_animation_count; ++index) {
        auto const action = static_cast<lc1::CharacterAnimation>(index);
        auto const name = villager->model.animation_name(action);
        if (name.empty())
            continue;
        auto const clip = villager_pose.model().find_animatinon(name);
        check(clip.has_value(), "configured villager animation exists in the asset");
        auto const seconds = villager_pose.model().animations()[*clip].duration() * 0.5F;
        villager->timed_animation = lc1::TimedCharacterAnimation{action, seconds};
        presentation.update(0.2F, {});
        auto const playback = *villager_pose.playback();
        check(playback.animation == *clip && std::abs(playback.time - seconds) < 0.001F,
              "villager presentation samples the simulation's clip and time");
        if (action == lc1::CharacterAnimation::Attack) {
            auto const &body = presentation.character_model(villager->keyid);
            auto const grip = *body.pose.model().find_node(villager->model.weapon_mount.value());
            auto const *sword = presentation.weapon_model(villager->keyid);
            check(sword && !sword->pose.playback(),
                  "villager Slash drives the sword from the hand animation");
            check_weapon_mount(*sword, body, grip);
        }
    }
    villager->timed_animation = lc1::TimedCharacterAnimation{};
    presentation.update(0, {});
    auto const &embedded_model = *presentation.character_model(villager->keyid).model;
    auto const &override_model = *presentation.character_model(override_character.keyid).model;
    check(embedded_model.has_embedded_materials() && override_model.has_embedded_materials(),
          "both villagers retain GLB material bindings");
    auto const draws = presentation.scene().draws();
    lc1::GpuTexture const *first_color = nullptr;
    bool distinct_colors = false;
    bool preserved_normal = false;
    for (std::size_t mesh_index = 0; mesh_index < embedded_model.meshes().size(); ++mesh_index) {
        auto const &embedded = embedded_model.embedded_material(mesh_index);
        auto const &overridden = override_model.embedded_material(mesh_index);
        check(overridden.base_color.texture &&
                  overridden.base_color.texture->image().extent() == vk::Extent2D{1, 1} &&
                  overridden.base_color.texture->color_space() == lc1::TextureColorSpace::Srgb,
              "YAML base color texture overrides the GLB base color slot");
        if (embedded.base_color.texture) {
            distinct_colors |= first_color && first_color != embedded.base_color.texture;
            first_color = embedded.base_color.texture;
        }
        if (embedded.normal.texture) {
            check(overridden.normal.texture && overridden.normal.texture->image().extent() ==
                                                   embedded.normal.texture->image().extent(),
                  "base color override preserves the embedded normal map");
            preserved_normal = true;
        }
        check(std::ranges::any_of(draws,
                                  [&](auto const &draw) {
                                      return draw.mesh == &embedded_model.meshes()[mesh_index] &&
                                             draw.material == &embedded;
                                  }),
              "scene binds each villager mesh to its authored material");
    }
    check(distinct_colors && preserved_normal, "villager uses multiple GLB textures");
    auto const *existing_model = &presentation.character_model(villager->keyid);
    auto entrant = *villager;
    ++entrant.keyid;
    while (std::ranges::any_of(state.characters,
                               [&](auto const &entry) { return entry.keyid == entrant.keyid; }))
        ++entrant.keyid;
    auto const entrant_id = entrant.keyid;
    auto const insert_at =
        std::ranges::lower_bound(state.characters, entrant_id, {}, &lc1::CharacterSnapshot::keyid);
    state.characters.insert(insert_at, std::move(entrant));
    auto const initial_capacity = presentation.object_capacity();
    presentation.update(0, {});
    check(&presentation.character_model(12) == existing_model &&
              &presentation.character_model(entrant_id) != existing_model &&
              presentation.object_capacity() > initial_capacity,
          "new roster entry creates an instance and preserves existing instances");
    std::erase_if(state.characters, [&](auto const &entry) { return entry.keyid == entrant_id; });
    presentation.update(0, {});
    check(presentation.object_capacity() == initial_capacity,
          "departed NPC releases its draw placements");
    rejects([&] { presentation.character_model(entrant_id); }, "departed NPC instance is gone");
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    lc1::scene::FpsCamera camera;
    std::filesystem::create_directories("artifacts");
    camera.set_zfar(350);
    camera.set_fov_y(65);
    camera.set_aspect_ratio(1.5F);
    int view = 0;
    for (auto const position :
         {glm::vec3{1, 2.2F, 82}, glm::vec3{24, 32, 86}, glm::vec3{-12, 1.65F, 106}}) {
        camera.set_position(position);
        camera.set_fov_y(view == 2 ? 45 : 65);
        camera.look_at(view == 0   ? glm::vec3{-9, 4, 120}
                       : view == 1 ? glm::vec3{-2, 2, 133}
                                   : glm::vec3{-23, 1.5F, 110});
        auto const camera_draws = presentation.scene().draws(camera.view_projection_matrix());
        check(camera_draws.size() == presentation.scene().draws().size() &&
                  std::ranges::any_of(
                      camera_draws,
                      [](auto const &draw) { return draw.outside_view && draw.casts_shadow; }),
              "off-camera terrain skips rasterization and retains shadow geometry");
        presentation.update_listener(camera);
        Capture image;
        double gpu_ms = 0;
        for (int warmup = 0; warmup < 20; ++warmup)
            image = capture(device, renderer, frame, camera, presentation.scene(),
                            {.width = 1200, .height = 800}, presentation.output(),
                            vk::Format::eR8G8B8A8Unorm, {}, &gpu_ms);
        std::ofstream file{std::format("artifacts/village-{}.ppm", view++), std::ios::binary};
        file << "P6\n1200 800\n255\n";
        for (std::size_t pixel = 0; pixel < image.output.size(); pixel += 4)
            for (int channel = 0; channel < 3; ++channel)
                file.put(static_cast<char>(image.output[pixel + channel]));
        check(file.good(), "village capture saved");
        std::cout << "Village view GPU ms: " << gpu_ms << '\n';
    }
    device.wait_idle();
}

void showcase_test(lc1::Device const &device)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Srgb}, vk::SampleCountFlagBits::e4};
    auto const blocks = lc1::demo::PbrShowcase::spawn_blocks();
    auto const continent = lc1::Continent::make_prototype(blocks);
    for (int z = -25; z <= 25; z += 2)
        check(lc1::WorldCollision{continent}.can_stand(continent.spawn() + glm::vec3{0, 0, z}, 0.3F,
                                                       1.8F),
              "showcase obstructs the main road");
    check(!lc1::WorldCollision{continent}.can_stand(continent.spawn() + glm::vec3{-13, 0, 15}, 0.3F,
                                                    1.8F),
          "showcase pedestal has no static collision");
    std::array<std::uint8_t, 4> const pixel{255, 255, 255, 255};
    lc1::GpuTexture white{device, {.width = 1, .height = 1}, pixel};
    lc1::ContinentView terrain{device, white, continent};
    lc1::demo::PbrShowcase scene{device, continent.spawn()};
    // Panel lettering is world text; the same view is captured with and without it.
    lc1::GpuFont font{device,
                      lc1::text::GlyphAtlas{"runtime/assets/fonts/LiberationSans-Regular.ttf"}};
    lc1::TextFrameInput const text{
        .font = &font, .world = {scene.labels().begin(), scene.labels().end()}, .screen = {}};
    std::vector<lc1::scene::SceneModel> draws{terrain.draw_items().begin(),
                                              terrain.draw_items().end()};
    auto const offset = draws.size();
    draws.insert(draws.end(), scene.draws().begin(), scene.draws().end());
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(draws.size()));
    lc1::scene::FpsCamera camera;
    camera.set_zfar(800);
    lc1::ObliqueCameraController camera_controller{continent.spawn()};
    camera_controller.apply(camera);
    std::vector lights{lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 0.3F},
                                     .direction = glm::normalize(glm::vec3{-1, -1, -1})})};
    lights.insert(lights.end(), scene.lights().begin(), scene.lights().end());
    auto save = [&](Capture const &result, char const *path, float exposure = 1.0F) {
        check_tone_map(result, exposure, true);
        std::ofstream image{path, std::ios::binary};
        image << "P6\n" << result.extent.width << ' ' << result.extent.height << "\n255\n";
        for (std::size_t i = 0; i < result.output.size(); i += 4)
            for (int c = 0; c < 3; ++c)
                image.put(static_cast<char>(result.output[i + c]));
        check(image.good(), "failed to save showcase capture");
    };
    std::filesystem::create_directories("artifacts");
    lc1::scene::Scene gi_scene;
    std::vector<lc1::scene::SceneModel *> gi_models;
    for (auto const &draw : draws)
        gi_models.push_back(gi_scene.add_model(draw));
    for (auto const &light : lights)
        gi_scene.add_light(light);
    auto timed_scene = [&](double &elapsed) {
        return capture(device, renderer, frame, camera, gi_scene, {.width = 800, .height = 600}, {},
                       vk::Format::eR8G8B8A8Srgb, {}, &elapsed);
    };
    double elapsed = 0;
    for (int i = 0; i < 4; ++i)
        timed_scene(elapsed);
    double direct_ms = 0;
    for (int i = 0; i < 8; ++i) {
        timed_scene(elapsed);
        direct_ms += elapsed / 8;
    }
    save(timed_scene(elapsed), "artifacts/ddgi-disabled.ppm");
    gi_scene.set_diffuse_gi(lc1::scene::DiffuseGi{.center = continent.spawn() + glm::vec3{0, 6, 0},
                                                  .sky_radiance = {0.08F, 0.105F, 0.14F}});
    timed_scene(elapsed);
    auto const initial_ms = elapsed;
    for (int i = 0; i < 16; ++i)
        timed_scene(elapsed);
    double gi_ms = 0;
    for (int i = 0; i < 8; ++i) {
        timed_scene(elapsed);
        gi_ms += elapsed / 8;
    }
    save(timed_scene(elapsed), "artifacts/ddgi-enabled.ppm");
    save(capture(device, renderer, frame, camera, gi_scene, {.width = 800, .height = 600},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/ddgi-daylight.ppm", 2.0F);
    auto const overview_camera = camera;
    camera.set_position(continent.spawn() + glm::vec3{-6, 1.65F, 4});
    camera.look_at(continent.spawn() + glm::vec3{-6, 0, 12});
    save(capture(device, renderer, frame, camera, gi_scene, {.width = 1200, .height = 800},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-ground.ppm", 2.0F);
    camera.set_position({-72, 1.2F, 110});
    camera.look_at({-82, 0.12F, 107.5F});
    save(capture(device, renderer, frame, camera, gi_scene, {.width = 1200, .height = 800},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-roadside.ppm", 2.0F);
    for (auto const &batch : terrain.grass_batches())
        gi_models[batch.draw_index]->visible = false;
    auto const bare_road =
        capture(device, renderer, frame, camera, gi_scene, {.width = 1200, .height = 800},
                {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb);
    save(bare_road, "artifacts/pbr-grass-zero.ppm", 2.0F);
    for (auto const &batch : terrain.grass_batches())
        gi_models[batch.draw_index]->visible = true;
    auto const grassy_road =
        capture(device, renderer, frame, camera, gi_scene, {.width = 1200, .height = 800},
                {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb);
    save(grassy_road, "artifacts/pbr-grass-full.ppm", 2.0F);
    check(bare_road.output != grassy_road.output, "grass density must change the rendered scene");
    for (auto const &batch : terrain.grass_batches())
        gi_models[batch.draw_index]->visible = batch.level <= 4;

    camera.set_position({-93, 0.65F, 108});
    camera.look_at({-95.4F, 0.1F, 105.5F});
    save(capture(device, renderer, frame, camera, gi_scene, {.width = 1200, .height = 800},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-roadside-detail.ppm", 2.0F);
    camera = overview_camera;
    gi_scene.set_diffuse_gi(lc1::scene::DiffuseGi{.center = continent.spawn() + glm::vec3{0, 6, 0},
                                                  .emissive_lighting = true});
    for (int i = 0; i < 128; ++i)
        timed_scene(elapsed);
    save(timed_scene(elapsed), "artifacts/ddgi-zero-sky.ppm");
    lc1::scene::Scene led_scene;
    for (auto const &draw : draws)
        led_scene.add_model(draw);
    // Explicit disable resets the shared renderer's previous daylight history.
    capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600});
    led_scene.set_diffuse_gi(lc1::scene::DiffuseGi{.center = continent.spawn() + glm::vec3{0, 6, 0},
                                                   .emissive_lighting = true});
    for (int i = 0; i < 32; ++i)
        capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600});
    ddgi_candidate_tests(device, frame);
    auto previous_led =
        capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600});
    float maximum_led_delta = 0;
    for (int i = 0; i < 32; ++i) {
        auto current_led =
            capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600});
        for (std::size_t pixel = 0; pixel < current_led.hdr.size(); ++pixel)
            for (int c = 0; c < 3; ++c)
                maximum_led_delta =
                    std::max(maximum_led_delta,
                             std::abs(current_led.hdr[pixel][c] - previous_led.hdr[pixel][c]));
        previous_led = std::move(current_led);
    }
    std::cout << "Static LED showcase maximum frame delta: " << maximum_led_delta << std::endl;
    check(maximum_led_delta < 0.005F, "static LED showcase must not flash across probe updates");
    save(capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/ddgi-led-only.ppm", 2.0F);
    camera.set_position(continent.spawn() + glm::vec3{-13, 3.3F, 28});
    camera.look_at(continent.spawn() + glm::vec3{-13, 1.2F, 15});
    save(capture(device, renderer, frame, camera, led_scene, {.width = 800, .height = 600},
                 {.exposure = 2.0F}, vk::Format::eR8G8B8A8Srgb),
         "artifacts/ddgi-led-near.ppm", 2.0F);
    camera = overview_camera;
    std::cout << "GPU scene 800x600, " << vk::to_string(renderer.sample_count()) << ": direct "
              << direct_ms << " ms, DDGI steady " << gi_ms << " ms, DDGI initialization "
              << initial_ms << " ms\n";
    for (int i = 0; i < 8; ++i)
        capture(device, renderer, frame, camera, lights, draws, {.width = 1200, .height = 800}, {},
                vk::Format::eR8G8B8A8Srgb);
    auto const overview =
        capture(device, renderer, frame, camera, lights, draws, {.width = 1200, .height = 800}, {},
                vk::Format::eR8G8B8A8Srgb, text);
    check(std::ranges::any_of(overview.hdr, [](auto p) { return p.r > 1; }),
          "showcase has no HDR emission");
    auto const unlettered = capture(device, renderer, frame, camera, lights, draws,
                                    {.width = 1200, .height = 800}, {}, vk::Format::eR8G8B8A8Srgb);
    check(overview.output != unlettered.output, "panel lettering is missing from the scene");
    save(overview, "artifacts/pbr-showcase.ppm");
    check(frame.ray_scene.draw_indices().size() ==
              static_cast<std::size_t>(std::ranges::count_if(
                  draws, [](auto const &draw) { return draw.visible && draw.casts_shadow; })),
          "printed exhibit labels must not cast duplicate shadows");
    camera.set_position(continent.spawn() + glm::vec3{13, 1.8F, 33});
    camera.look_at(continent.spawn() + glm::vec3{13, 2.9F, 15});
    save(capture(device, renderer, frame, camera, lights, draws, {.width = 1000, .height = 750}, {},
                 vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-transforms.ppm");
    camera.set_position(continent.spawn() + glm::vec3{-13, 8, 4});
    camera.look_at(continent.spawn() + glm::vec3{-13, 1, -9});
    save(capture(device, renderer, frame, camera, lights, draws, {.width = 1000, .height = 600}, {},
                 vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-normals.ppm");
    // Check a ground-level view and actual emission-only rendering in the same world.
    camera.set_position(continent.spawn() + glm::vec3{-13, 3.3F, 34});
    camera.look_at(continent.spawn() + glm::vec3{-13, 2.5F, 15});
    save(capture(device, renderer, frame, camera, {}, draws, {.width = 800, .height = 500}, {},
                 vk::Format::eR8G8B8A8Srgb),
         "artifacts/pbr-emission.ppm");
    scene.update(1.0F);
    std::copy(scene.draws().begin(), scene.draws().end(), draws.begin() + offset);
    capture(device, renderer, frame, camera, lights, draws, {.width = 127, .height = 81}, {},
            vk::Format::eR8G8B8A8Srgb);
}

} // namespace

int main(int argc, char **argv)
{
    try {
        bool const xinyuehu_only = argc == 2 && std::string_view{argv[1]} == "--xinyuehu";
        bool const inventory_only = argc == 2 && std::string_view{argv[1]} == "--inventory";
        bool const giantess_only = argc == 2 && std::string_view{argv[1]} == "--giantess";
        bool const animation_only = argc == 2 && std::string_view{argv[1]} == "--model-animation";
        bool const player_only = argc == 2 && std::string_view{argv[1]} == "--player-models";
        bool const first_person_only = argc == 2 && std::string_view{argv[1]} == "--first-person";
        bool const particles_only = argc == 2 && std::string_view{argv[1]} == "--particles";
        bool const torch_only = argc == 2 && std::string_view{argv[1]} == "--torch";
        bool const ddgi_only = argc == 2 && std::string_view{argv[1]} == "--ddgi";
        bool const fog_only = argc == 2 && std::string_view{argv[1]} == "--fog";
        bool const village_only = argc == 2 && std::string_view{argv[1]} == "--village";
        bool const showcase_only = argc == 2 && std::string_view{argv[1]} == "--showcase";
        check(argc == 1 || animation_only || player_only || showcase_only || torch_only ||
                  particles_only || first_person_only || village_only || fog_only || ddgi_only ||
                  inventory_only || giantess_only || xinyuehu_only,
              "usage: lc1_pbr_tests "
              "[--xinyuehu|--giantess|--model-animation|--player-models|--showcase|--torch|--"
              "particles|--"
              "first-person|--"
              "village|--fog|--ddgi|--inventory]");
        lc1::VulkanLoader loader;
        lc1::Window window{64, 64, "PBR GPU tests"};
        glfwHideWindow(window.handle());
        auto extensions = window.required_instance_extensions();
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
        lc1::Instance instance{loader, std::move(extensions), {"VK_LAYER_KHRONOS_validation"}};
        instance.setup_debug_messenger();
        lc1::Surface surface{instance, window};
        auto device = lc1::test::make_render_device(instance, *surface.raii());
        if (xinyuehu_only) {
            xinyuehu_test(device);
            device.wait_idle();
            std::cout << "Xinyuehu NPC GPU capture passed\n";
            return 0;
        }
        if (giantess_only) {
            giantess_test(device);
            device.wait_idle();
            std::cout << "Giantess scene GPU capture passed\n";
            return 0;
        }
        if (inventory_only) {
            inventory_preview_test(device, loader, instance, window);
            std::cout << "Inventory preview and UI GPU tests passed\n";
            return 0;
        }
        if (fog_only) {
            for (auto samples : {vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4}) {
                fog_test(device, samples);
                particle_render_test(device, samples);
            }
            std::cout << "Distance fog and particle regression GPU tests passed\n";
            return 0;
        }
        if (village_only) {
            village_test(device);
            std::cout << "Village GPU capture passed\n";
            return 0;
        }
        if (first_person_only) {
            first_person_test(device);
            std::cout << "First-person visibility GPU tests passed\n";
            return 0;
        }
        if (particles_only || torch_only) {
            particle_render_test(device, vk::SampleCountFlagBits::e1);
            particle_render_test(device, vk::SampleCountFlagBits::e4);
            if (particles_only) {
                std::cout << "Transparency, sorting, depth and Bloom GPU tests passed\n";
                return 0;
            }
        }
        if (torch_only) {
            torch_test(device);
            std::cout << "Torch GPU tests passed\n";
            return 0;
        }
        if (player_only) {
            player_models_test(device);
            device.wait_idle();
            std::cout << "Imported player and weapon swing GPU tests passed\n";
            return 0;
        }
        if (ddgi_only) {
            ddgi_tests(device);
            return 0;
        }
        if (animation_only) {
            model_animation_test(device);
            device.wait_idle();
            std::cout << "Model node animation GPU tests passed\n";
            return 0;
        }
        if (showcase_only) {
            showcase_test(device);
            device.wait_idle();
            std::cout << "Terrain, grass density and showcase GPU tests passed\n";
            return 0;
        }
        particle_render_test(device, vk::SampleCountFlagBits::e1);
        particle_render_test(device, vk::SampleCountFlagBits::e4);
        fog_test(device, vk::SampleCountFlagBits::e1);
        fog_test(device, vk::SampleCountFlagBits::e4);
        ddgi_tests(device);
        mutable_material_tests(device);
        material_tests(device, vk::SampleCountFlagBits::e1);
        material_tests(device, vk::SampleCountFlagBits::e4);
        normal_map_tests(device, vk::SampleCountFlagBits::e1);
        normal_map_tests(device, vk::SampleCountFlagBits::e4);
        model_animation_test(device);
        showcase_test(device);
        device.wait_idle();
        std::cout << "PBR factors, BRDF, textures, HDR, tone mapping, MSAA, resize, node animation "
                     "and mutable materials "
                     "lifetime passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
