#include "capture.hpp"
#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include "tests.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <limits>

namespace tests::pbr {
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
    scene.add_model({.asset = &triangle, .material = &material})->state.casts_shadow = false;
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.sky_radiance = {0.1F, 0.1F, 0.1F}});
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 3});
    camera.look_at({0, 0, 0});
    auto frame = renderer.make_frame_resources(1);
    capture(device, renderer, frame, camera, scene, extent);

    // Give only the test slot transfer access. The normal passes update its descriptors.
    std::array slots{&frame.attachments->shadow_visibility, &frame.attachments->scene_surface,
                     &frame.ddgi_resolved};
    for (auto *slot : slots) {
        auto const format = slot->value().format();
        auto const size = slot->value().extent();
        slot->emplace(device, format, size, 1, vk::SampleCountFlagBits::e1,
                      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                          vk::ImageUsageFlagBits::eTransferSrc |
                          (slot == &frame.attachments->shadow_visibility
                               ? vk::ImageUsageFlagBits::eStorage
                               : vk::ImageUsageFlags{}),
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
    auto *receiver_model = scene.add_model({.asset = &plane, .material = &receiver});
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
        receiver_model->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{x, 0, 0});
        camera.set_position({x, 0, 4});
        camera.look_at({x, 0, 0});
        auto const value = render();
        near(value.r, 0.04F, "DDGI cascades keep far receivers lit at x=" + std::to_string(x),
             0.01F);
    }
    receiver_model->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{2300, 0, 0});
    camera.set_position({2300, 0, 4});
    camera.look_at({2300, 0, 0});
    near(render().r, 0.02F, "outside the last cascade a vertical surface sees half the sky",
         0.002F);
    receiver_model->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{800, 0, 0});
    camera.set_position({800, 0, 4});
    // Crossing a grid-cell boundary must retain coarse coverage while fresh near
    // cells fill; this also catches histories accidentally copied across cascades.
    scene.set_diffuse_gi(
        lc1::scene::DiffuseGi{.center = {260, 0, 0}, .sky_radiance = {0.08F, 0.04F, 0.02F}});
    for (int i = 0; i < 8; ++i)
        near(render().r, 0.04F, "DDGI cascade scrolling preserves far light", 0.01F);
    receiver_model->state.world_transform = glm::mat4{1};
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
    auto *emitter = scene.add_model({.asset = &emitter_plane, .material = &emission});
    emitter->state.world_transform =
        glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) * facing_receiver;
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
    emitter->state.casts_shadow = false;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, 0, "DDGI excludes emissive geometry removed from the shared ray scene");
    emitter->state.casts_shadow = true;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, bounced.r, "rejoining the TLAS restores the offscreen emission", 0.005F);
    // A static one-metre LED must not blink when the camera and scene are fixed.
    emitter->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) *
                                     facing_receiver * glm::scale(glm::mat4{1}, glm::vec3{0.025F});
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
        emitter->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, distance}) *
                                         facing_receiver *
                                         glm::scale(glm::mat4{1}, glm::vec3{0.025F});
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
    emitter->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, 2}) *
                                     facing_receiver *
                                     glm::scale(glm::mat4{1}, glm::vec3{-0.025F, 0.025F, 0.025F});
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    near(render().r, 0.0735F, "mirrored LED preserves its emitting side", 0.005F);
    emission.parameters.emissive_factor = {0, 0, 0};
    check(render().r < 0.001F, "near LED switch-off does not retain a frozen bright value");
    emission.parameters.emissive_factor = {2, 2, 2};
    emitter->state.world_transform =
        glm::translate(glm::mat4{1}, glm::vec3{0, 0, 5}) * facing_receiver;
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    render();
    // Exclude the receiver from shadow rays to isolate the offscreen wall's
    // reflected direct light. Its visible normal faces away from the sun.
    receiver_model->state.casts_shadow = false;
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
    receiver_model->state.casts_shadow = true;
    emission.parameters.emissive_factor = {2, 2, 2};
    scene.set_diffuse_gi(std::nullopt);
    render();
    scene.set_diffuse_gi(lc1::scene::DiffuseGi{.emissive_lighting = true});
    render();
    // The blocker is behind the camera: visible receiver geometry is unchanged.
    lc1::MaterialInfo black;
    black.parameters.base_color_factor = {0, 0, 0, 1};
    black.parameters.metallic_factor = 0;
    scene.add_model({.asset = &plane, .material = &black})->state.world_transform =
        glm::translate(glm::mat4{1}, glm::vec3{0, 0, 4.5F}) * facing_receiver;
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
} // namespace tests::pbr
