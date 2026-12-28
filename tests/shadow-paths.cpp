#include "render-device.hpp"

#include "lc1/image.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/scene/camera.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/vk/core/device.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/surface.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/render/renderer.hpp"
#include "lc1/vk/resources/gpu-texture.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iostream>
#include <stdexcept>

namespace {

void check(bool condition, char const *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// Exercise actual draw calls and shader reads, not just pipeline construction.
std::vector<std::uint8_t> render(lc1::Device const &device, lc1::Renderer &renderer,
                                 lc1::FrameResources &frame, lc1::scene::FpsCamera &camera,
                                 std::span<lc1::scene::Light const> lights,
                                 std::span<lc1::scene::Model const> draws,
                                 vk::Extent2D extent = {64, 64}, bool gi = false)
{
    lc1::GpuImage output{device,
                         vk::Format::eR8G8B8A8Unorm,
                         extent,
                         1,
                         vk::SampleCountFlagBits::e1,
                         vk::ImageUsageFlagBits::eColorAttachment |
                             vk::ImageUsageFlagBits::eTransferSrc,
                         vk::ImageAspectFlagBits::eColor};
    auto readback = device.allocator().createBuffer(
        {.size = extent.width * extent.height * 4, .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    lc1::scene::Scene scene;
    if (gi)
        scene.set_diffuse_gi(lc1::scene::DiffuseGi{.sky_radiance = glm::vec3{0.2F}});
    for (auto const &light : lights)
        scene.add_light(light);
    for (auto const &draw : draws)
        scene.add_model(draw);
    camera.set_aspect_ratio(static_cast<float>(extent.width) / extent.height);
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &wrapped) {
        auto const &commands = wrapped.raii();
        output.transition_layout(commands, vk::ImageLayout::eUndefined,
                                 vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::PipelineStageFlagBits2::eNone, {},
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite);
        lc1::RenderTarget const target{&output.view(), extent};
        renderer.record(wrapped, frame, target, scene, camera);
        output.transition_layout(commands, vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::ImageLayout::eTransferSrcOptimal,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite,
                                 vk::PipelineStageFlagBits2::eCopy,
                                 vk::AccessFlagBits2::eTransferRead);
        vk::BufferImageCopy const copy{
            .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
            .imageExtent = {extent.width, extent.height, 1},
        };
        commands.copyImageToBuffer(*output.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                                   copy);
        vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                         .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                         .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
    });
    std::vector<std::uint8_t> pixels(extent.width * extent.height * 4);
    readback.getAllocation().copyToMemory(0, pixels.data(), pixels.size());
    return pixels;
}

void exercise(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    lc1::GpuTexture texture{
        device, lc1::Image::load_from_file("runtime/client/assets/textures/prototype-white.png"),
        lc1::TextureColorSpace::Srgb};
    auto material =
        lc1::MaterialInfo{.parameters = {.metallic_factor = 0.0F, .roughness_factor = 0.8F},
                          .base_color = {.texture = &texture}};
    std::array const vertices{
        lc1::Vertex{.position = {-2, 0, -2}, .uv = {0, 0}},
        lc1::Vertex{.position = {-2, 0, 2}, .uv = {0, 1}},
        lc1::Vertex{.position = {2, 0, 2}, .uv = {1, 1}},
        lc1::Vertex{.position = {2, 0, -2}, .uv = {1, 0}},
    };
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    lc1::scene::GpuModel mesh{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                           std::span<std::uint32_t const>{indices}}};
    std::array draws{lc1::scene::Model{.asset = &mesh, .material = &material}};
    std::array const lights{
        lc1::scene::to_light(lc1::scene::DirectionalLight{.base = {}, .direction = {0, -1, 0}})};
    lc1::scene::FpsCamera camera;
    camera.set_zfar(50.0F);
    camera.set_position({0, 4, 5});
    camera.look_at({0, 0, 0});
    auto normal_frame = renderer.make_frame_resources(2);
    auto second_frame = renderer.make_frame_resources(1);

    auto const first_lit = render(device, renderer, normal_frame, camera, lights, draws);
    check(normal_frame.ray_scene.address() != 0 && normal_frame.attachments->shadow_visibility,
          "normal rendering did not prepare ray-query resources");
    check(render(device, renderer, second_frame, camera, lights, draws) == first_lit,
          "fresh frame slot changed a static hard-lit scene");

    {
        lc1::Renderer material_renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
        lc1::GraphicsSettings settings;
        settings.shadows = false;
        settings.ddgi = false;
        material_renderer.apply_settings(settings);
        auto frame = material_renderer.make_frame_resources(2);
        auto const dark = render(device, material_renderer, frame, camera, {}, draws);
        auto const sky =
            render(device, material_renderer, frame, camera, {}, draws, {64, 64}, true);
        constexpr auto center = (32 * 64 + 32) * 4;
        check(sky[center] > dark[center] && !frame.ddgi_rays && !frame.attachments->scene_surface,
              "sky illuminates diffuse receivers without DDGI or ray resources");
        std::array<std::uint8_t, 4> const red{255, 0, 0, 255};
        lc1::GpuTexture red_texture{device, {1, 1}, red, lc1::TextureColorSpace::Srgb};
        auto other_material = material;
        std::array material_draws{lc1::scene::Model{.asset = &mesh, .material = &material},
                                  lc1::scene::Model{.asset = &mesh, .material = &other_material}};
        for (std::size_t i = 0; i < material_draws.size(); ++i)
            material_draws[i].state.world_transform =
                glm::translate(glm::mat4{1}, glm::vec3{i == 0 ? -1.1F : 1.1F, 0, 0}) *
                glm::scale(glm::mat4{1}, glm::vec3{0.5F});
        auto const shared =
            render(device, material_renderer, frame, camera, lights, material_draws);
        other_material.base_color.texture = &red_texture;
        auto const changed =
            render(device, material_renderer, frame, camera, lights, material_draws);
        check(changed != shared, "changing one shared material texture did not change pixels");
        std::swap(material_draws[0], material_draws[1]);
        check(render(device, material_renderer, frame, camera, lights, material_draws) == changed,
              "draw reordering changed material texture bindings");
        other_material.base_color.texture = &texture;
        check(render(device, material_renderer, frame, camera, lights, material_draws) == shared,
              "restoring shared texture bindings retained stale material descriptors");
    }

    // Rebuild the frame with empty input spans, then restore them on both slots.
    // Stale callbacks must not retain the previous draws or skip clearing/tone mapping.
    auto const empty = render(device, renderer, normal_frame, camera, {}, {});
    check(normal_frame.ray_scene.draw_indices().empty(), "empty frame retained shadow casters");
    check(empty != first_lit, "empty draw list retained the lit scene");
    // The first pixel lies outside this fixture's ground plane and supplies its
    // tone-mapped background color without depending on UNORM rounding.
    for (std::size_t i = 0; i < empty.size(); ++i)
        check(empty[i] == first_lit[i % 4], "empty frame did not clear the entire output");

    auto empty_slot = renderer.make_frame_resources(0);
    check(render(device, renderer, empty_slot, camera, {}, {}) == empty &&
              empty_slot.ray_scene.address() != 0 && empty_slot.ray_scene.draw_indices().empty(),
          "a zero-capacity slot's first frame must build a valid empty TLAS");

    constexpr vk::Extent2D unlit_extent{64, 64};
    auto const unlit = render(device, renderer, second_frame, camera, {}, draws, unlit_extent);
    constexpr auto center =
        (unlit_extent.height / 2 * unlit_extent.width + unlit_extent.width / 2) * 4;
    check(unlit[center] == 0 && unlit[center + 1] == 0 && unlit[center + 2] == 0 &&
              unlit[center + 3] == 255,
          "frame without lights retained stale lighting or skipped geometry");
    check(render(device, renderer, normal_frame, camera, lights, draws) == first_lit,
          "restoring geometry after an empty frame changed the lit scene");
    check(normal_frame.ray_scene.draw_indices().size() == 1,
          "restoring geometry after an empty frame did not rebuild the TLAS");
    check(render(device, renderer, second_frame, camera, lights, draws) == first_lit,
          "restoring lights changed the lit scene");

    // Printed labels remain visible without entering the shadow-caster path.
    // Exercise an empty TLAS and invalidate history when caster membership changes.
    draws[0].state.casts_shadow = false;
    auto const no_caster = render(device, renderer, normal_frame, camera, lights, draws);
    check(no_caster == first_lit && normal_frame.ray_scene.draw_indices().empty(),
          "non-caster must remain visible without entering the TLAS");
    draws[0].state.casts_shadow = true;
    render(device, renderer, normal_frame, camera, lights, draws);
    check(normal_frame.ray_scene.draw_indices().size() == 1, "caster must rejoin the TLAS");

    // Resize both slots, then restore the original extent. Each render waits for
    // completion, so shared temporal resources are idle before resizing.
    auto const live_bytes = [&] {
        vk::DeviceSize bytes = 0;
        for (auto const &heap : device.allocator().getHeapBudgets())
            bytes += heap.statistics.allocationBytes;
        return bytes;
    };
    // Both slots are warm. Only the first needs to allocate the larger scene images.
    constexpr vk::Extent2D larger{320, 160};
    auto const resized = render(device, renderer, second_frame, camera, lights, draws, larger);
    auto const after_resize = live_bytes();
    check(render(device, renderer, normal_frame, camera, lights, draws, larger) == resized,
          "resized frame slots produced different static images");
    check(live_bytes() <= after_resize, "rotating slots duplicated the resized scene images");
    check(render(device, renderer, normal_frame, camera, lights, draws) == first_lit,
          "resizing changed a static hard-lit scene");
    check(render(device, renderer, second_frame, camera, lights, draws) == first_lit,
          "restoring the second frame slot changed a static hard-lit scene");

    // Reflect the symmetric ground plane to exercise winding and BLAS transforms.
    draws[0].state.world_transform = glm::scale(glm::mat4{1}, glm::vec3{-1, 1, 1});
    render(device, renderer, normal_frame, camera, lights, draws);

    // An elevated patch casts a visible shadow on the ground. Toggling only its
    // caster membership must change pixels, catching a missing/incorrect TLAS lookup.
    auto occlusion_frame = renderer.make_frame_resources(2);
    std::array occlusion_draws{
        lc1::scene::Model{.asset = &mesh, .material = &material},
        lc1::scene::Model{.asset = &mesh, .material = &material},
    };
    occlusion_draws[1].state.world_transform =
        glm::scale(glm::translate(glm::mat4{1}, glm::vec3{0, 1, 0}), glm::vec3{0.3F});
    occlusion_draws[1].state.casts_shadow = false;
    auto const unshadowed =
        render(device, renderer, occlusion_frame, camera, lights, occlusion_draws);
    occlusion_draws[1].state.casts_shadow = true;
    auto const shadowed =
        render(device, renderer, occlusion_frame, camera, lights, occlusion_draws);
    std::size_t darker_pixels = 0;
    for (std::size_t i = 0; i < shadowed.size(); i += 4) {
        int const before = unshadowed[i] + unshadowed[i + 1] + unshadowed[i + 2];
        int const after = shadowed[i] + shadowed[i + 1] + shadowed[i + 2];
        if (before > after + 30)
            ++darker_pixels;
    }
    check(darker_pixels > 10, "TLAS occluder did not produce a visible ray-query shadow");
    occlusion_draws[1].state.casts_shadow = false;
    check(render(device, renderer, occlusion_frame, camera, lights, occlusion_draws) == unshadowed,
          "removing the TLAS occluder did not restore the unshadowed image");
    occlusion_draws[1].state.view_visible = false;
    auto const hidden_unshadowed =
        render(device, renderer, occlusion_frame, camera, lights, occlusion_draws);
    occlusion_draws[1].state.casts_shadow = true;
    auto const hidden_shadowed =
        render(device, renderer, occlusion_frame, camera, lights, occlusion_draws);
    std::size_t hidden_shadow_pixels = 0;
    for (std::size_t i = 0; i < hidden_shadowed.size(); i += 4) {
        int const before =
            hidden_unshadowed[i] + hidden_unshadowed[i + 1] + hidden_unshadowed[i + 2];
        int const after = hidden_shadowed[i] + hidden_shadowed[i + 1] + hidden_shadowed[i + 2];
        if (before > after + 30)
            ++hidden_shadow_pixels;
    }
    check(hidden_shadow_pixels > 10, "camera-hidden geometry must keep its full ray-query shadow");
    // Move a raster-hidden caster using only its joint. The draw transforms and both
    // BLAS addresses stay fixed while the skinned mesh crosses the receiver's shadow ray.
    std::vector<lc1::Vertex> floor(vertices.begin(), vertices.end());
    auto patch = floor;
    for (auto &vertex : patch)
        vertex.position = vertex.position * 0.3F + glm::vec3{0, 1, 0};
    std::vector<std::uint32_t> face(indices.begin(), indices.end());
    lc1::scene::SkinnedMesh skin{
        .node = 1,
        .skin = {.joints = {2}, .inverse_bind_matrices = {glm::mat4{1}}},
        .vertices = patch,
        .indices = face,
        .influences = std::vector<lc1::scene::VertexInfluences>(
            patch.size(), {.joints = {0, 0, 0, 0}, .weights = {1, 0, 0, 0}})};
    // Keep a single-joint reference to compare against a deformable caster below.
    lc1::scene::GpuModel rigid_patch{
        device, lc1::scene::ModelDefinition::Source{{{floor, face}, {patch, face}},
                                                    {{.mesh_index = 0}, {.mesh_index = 1}, {}},
                                                    {},
                                                    {skin}}};
    // A second joint influences one vertex, so moving the first changes the mesh shape.
    skin.skin.joints.push_back(0);
    skin.skin.inverse_bind_matrices.push_back(glm::mat4{1});
    skin.influences.front() = {.joints = {0, 1, 0, 0}, .weights = {0.75F, 0.25F, 0, 0}};
    auto second_skin = skin;
    second_skin.node = 3;
    second_skin.skin.joints = {4, 0};
    lc1::scene::GpuModel moving_patch{
        device, lc1::scene::ModelDefinition::Source{{{floor, face}, {patch, face}},
                                                    {{.name = "floor", .mesh_index = 0},
                                                     {.name = "caster", .mesh_index = 1},
                                                     {.name = "joint"},
                                                     {.name = "second caster", .mesh_index = 1},
                                                     {.name = "second joint"}},
                                                    {},
                                                    {std::move(skin), std::move(second_skin)}}};
    std::array skinned{lc1::scene::Model{.asset = &moving_patch, .material = &material}};
    skinned.front().state.use_view_indices = true;
    skinned.front().state.view_hidden_nodes = {false, true, false, true, false};
    // Scene snapshots must survive pose changes and entry removal even when deformation
    // results are reused. A world transform must not enter local-space skinning.
    lc1::scene::Scene cached_scene;
    auto *cached_model = cached_scene.add_model(skinned.front());
    auto const original_draws = cached_scene.draws();
    auto const original_vertices = *original_draws[1].skinned_vertices;
    cached_model->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{3, 0, 0});
    auto translated_draws = cached_scene.draws();
    check(*translated_draws[1].skinned_vertices == original_vertices &&
              translated_draws[1].model_matrix != original_draws[1].model_matrix,
          "world translation must preserve local skinned vertices and update draw transforms");
    cached_model->state.set_local_transform(2, {.translation = {6, 0, 0}});
    auto const changed_draws = cached_scene.draws();
    check(*changed_draws[1].skinned_vertices != original_vertices &&
              *original_draws[1].skinned_vertices == original_vertices,
          "changing a joint must update new geometry without modifying old snapshots");
    cached_model->state.reset_pose();
    check(*cached_scene.draws()[1].skinned_vertices == original_vertices,
          "reset pose must restore skinning after an animated pose");
    cached_scene.remove_model(cached_model);
    check(*original_draws[1].skinned_vertices == original_vertices,
          "removing the scene model must preserve an existing CPU vertex snapshot");

    // A translated copy shares deformation, but its raster coverage is independent.
    lc1::scene::Scene twins;
    auto *nearby = twins.add_model({.asset = &moving_patch, .material = &material});
    auto *far = twins.add_model({.asset = &moving_patch, .material = &material});
    far->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{100, 0, 0});
    auto const together = twins.draws(camera.view_projection_matrix(), true);
    check(together[1].skinned_vertices &&
              together[1].skinned_vertices == together[4].skinned_vertices &&
              together[0].outside_view != together[3].outside_view &&
              together[1].outside_view != together[4].outside_view,
          "identical poses share local vertices while rigid and skinned meshes cull per placement");
    nearby->state.set_local_transform(2, {.translation = {100, 0, 0}});
    auto const split = twins.draws(camera.view_projection_matrix(), true);
    check(split[1].outside_view && split[4].outside_view &&
              *split[1].skinned_vertices != *split[4].skinned_vertices &&
              split[2].skinned_vertices == split[5].skinned_vertices &&
              *together[1].skinned_vertices == original_vertices,
          "moving one joint separates only its binding and preserves offscreen ray geometry");
    nearby->state.reset_pose();
    auto const joined = twins.draws();
    check(joined[1].skinned_vertices == joined[4].skinned_vertices,
          "matching poses can share again after diverging");

    // A multi-mesh batch must produce the same vertices as direct serial deformation.
    auto dense_patch = patch;
    dense_patch.resize(8193, patch.front()); // Include a partial compute group.
    dense_patch.back().tangent = {1, 0, 0, -1};
    dense_patch.back().color = {0.3F, 0.5F, 0.8F};
    dense_patch.back().uv = {0.25F, 0.75F};
    std::vector<lc1::scene::SkinnedMesh> dense_skins;
    for (std::size_t i = 0; i < 4; ++i)
        dense_skins.push_back(
            {.node = i,
             .skin = {.joints = {4, 5}, .inverse_bind_matrices = {glm::mat4{1}, glm::mat4{1}}},
             .vertices = dense_patch,
             .indices = face,
             .influences = std::vector<lc1::scene::VertexInfluences>(
                 dense_patch.size(), {.joints = {0, 1, 0, 0}, .weights = {0.5F, 0.5F, 0, 0}})});
    // Distinct influences across workgroups catch wrong strides and skipped weight lanes.
    dense_skins.front().influences[128] = {.joints = {1, 0, 0, 1},
                                           .weights = {0.125F, 0.25F, 0.125F, 0.5F}};
    dense_skins.front().influences.back() = {.joints = {1, 1, 1, 0}, .weights = {0, 0, 0, 1}};
    lc1::scene::GpuModel dense_model{
        device,
        lc1::scene::ModelDefinition::Source{
            {{dense_patch, face}},
            {{.mesh_index = 0}, {.mesh_index = 0}, {.mesh_index = 0}, {.mesh_index = 0}, {}, {}},
            {},
            std::move(dense_skins)}};
    lc1::scene::Scene batch_scene;
    auto *batch_model = batch_scene.add_model({.asset = &dense_model, .material = &material});
    // Neither joint is in view, but their equally weighted blend is. Moving
    // both beyond the right plane must preserve the off-camera caster for rays.
    auto const projection = camera.view_projection_matrix();
    batch_model->state.set_local_transform(4, {.translation = {100, 0, 0}});
    batch_model->state.set_local_transform(5, {.translation = {120, 0, 0}});
    auto const offscreen = batch_scene.draws(projection, false);
    check(offscreen[0].outside_view && !offscreen[0].skinned_vertices &&
              batch_scene.draws(projection, true)[0].skinned_vertices,
          "off-camera skin may skip deformation only for raster-only draws");
    batch_model->state.set_local_transform(5, {.translation = {-100, 0, 0}});
    auto const crossing = batch_scene.draws(projection, false);
    check(!crossing[0].outside_view && crossing[0].skinned_vertices &&
              *crossing[0].skinned_vertices ==
                  batch_model->state.skin_vertices(dense_model.skins()[0]),
          "joint motion brings a blended skin back into view with its current pose");
    batch_model->state.set_local_transform(5, {});
    batch_model->state.set_local_transform(4, {.translation = {2, 3, 4}});
    auto const batch_draws = batch_scene.draws();
    for (std::size_t i = 0; i < dense_model.skins().size(); ++i) {
        check(*batch_draws[i].skinned_vertices ==
                  batch_model->state.skin_vertices(dense_model.skins()[i]),
              "batched skinning must match serial vertex output exactly");
        auto const &draw = batch_draws[i];
        auto lower = draw.skinned_vertices->front().position;
        auto upper = lower;
        for (auto const &vertex : *draw.skinned_vertices) {
            lower = glm::min(lower, vertex.position);
            upper = glm::max(upper, vertex.position);
        }
        check(draw.skinned_bounds == std::array{lower, upper} &&
                  draw.skinned_has_tangents ==
                      std::ranges::all_of(*draw.skinned_vertices, lc1::valid_tangent_frame),
              "deformation metadata must describe the same snapshot as its vertices");
    }

    // Compare the actual compute output with CPU skinning across workgroup boundaries.
    {
        auto instance = *batch_model;
        instance.state.set_local_transform(4, {.translation = {1, 0, 0},
                                               .rotation = glm::angleAxis(.25F, glm::vec3{0, 0, 1}),
                                               .scale = {-3, 2, 0.5F}});
        auto const expected = instance.state.skin_vertices(dense_model.skins().front());
        auto frame = renderer.make_frame_resources(4);
        render(device, renderer, frame, camera, lights, std::span{&instance, 1});
        auto const bytes = expected.size() * sizeof(lc1::Vertex);
        auto result = device.allocator().createBuffer(
            {.size = bytes, .usage = vk::BufferUsageFlagBits::eTransferDst},
            {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
             .usage = vma::MemoryUsage::eAuto});
        lc1::one_time_submit(device, [&](vk::raii::CommandBuffer const &commands) {
            vk::MemoryBarrier2 const ready{
                .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                .dstAccessMask = vk::AccessFlagBits2::eTransferRead};
            commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(ready));
            commands.copyBuffer(*frame.skinned_geometry.front().mesh->vertex_buffer(), *result,
                                vk::BufferCopy{.size = bytes});
            vk::MemoryBarrier2 const host{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                          .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                          .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                          .dstAccessMask = vk::AccessFlagBits2::eHostRead};
            commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(host));
        });
        std::vector<lc1::Vertex> actual(expected.size());
        result.getAllocation().copyToMemory(0, actual.data(), bytes);
        for (std::size_t i = 0; i < actual.size(); ++i) {
            auto const &a = actual[i];
            auto const &b = expected[i];
            check(glm::distance(a.position, b.position) < 1e-5F &&
                      glm::distance(a.normal, b.normal) < 1e-5F &&
                      glm::distance(a.tangent, b.tangent) < 1e-5F && a.color == b.color &&
                      a.uv == b.uv,
                  "compute skinning must match the CPU reference including mirrored tangents");
        }
    }

    batch_model->state.set_local_transform(4, {.translation = {3, 4, 5}});
    auto const repeated_draws = batch_scene.draws();
    check(*repeated_draws[0].skinned_vertices ==
                  batch_model->state.skin_vertices(dense_model.skins()[0]) &&
              *batch_draws[0].skinned_vertices != *repeated_draws[0].skinned_vertices,
          "reused workers must produce a new pose without modifying earlier snapshots");
    batch_model->state.set_local_transform(4, {});
    batch_model->state.set_local_transform(5, {.scale = {-1, -1, -1}});
    bool singular_rejected = false;
    try {
        static_cast<void>(batch_scene.draws());
    }
    catch (lc1::Error const &) {
        singular_rejected = true;
    }
    check(singular_rejected, "a singular blended pose must propagate its worker exception");
    singular_rejected = false;
    try {
        static_cast<void>(
            batch_scene.draws(projection, true, lc1::scene::Scene::Skinning::Compute));
    }
    catch (lc1::Error const &) {
        singular_rejected = true;
    }
    check(singular_rejected, "compute skinning rejects singular blends before submission");
    batch_model->state.reset_pose();
    auto moved_scene = std::move(batch_scene);
    check(*moved_scene.draws()[0].skinned_vertices ==
              batch_model->state.skin_vertices(dense_model.skins()[0]),
          "workers must remain usable after a rejected batch and scene move");

    auto skin_frame = renderer.make_frame_resources(4);
    skinned.front().state.set_local_transform(2, {.translation = {6, 0, 0}});
    skinned.front().state.set_local_transform(4, {.translation = {-6, 0, 0}});
    auto const clear = render(device, renderer, skin_frame, camera, lights, skinned);
    auto const tlas = skin_frame.ray_scene.address();
    auto const blas = skin_frame.skinned_geometry[1].mesh->acceleration_structure_address();
    skinned.front().state.set_local_transform(2, {});
    auto const occluded = render(device, renderer, skin_frame, camera, lights, skinned);
    check(skin_frame.ray_scene.address() == tlas &&
              skin_frame.skinned_geometry[1].mesh->acceleration_structure_address() == blas,
          "a joint-only pose change must reuse the slot's TLAS and BLAS allocations");
    check(clear[center] > occluded[center] + 30,
          "the updated TLAS must trace the hidden caster at its new skinned bounds");

    // Two hidden casters can share a BLAS without sharing their TLAS transforms.
    // Compare cold history on both sides. The previous frame accumulated a moving shadow.
    renderer.reset_history();
    auto const single = render(device, renderer, skin_frame, camera, lights, skinned);
    std::array rigid{lc1::scene::Model{.asset = &rigid_patch, .material = &material}};
    rigid.front().state.use_view_indices = true;
    rigid.front().state.view_hidden_nodes = {false, true, false};
    auto rigid_frame = renderer.make_frame_resources(2);
    renderer.reset_history();
    check(render(device, renderer, rigid_frame, camera, lights, rigid) == single,
          "a single-joint caster preserves the full shadow of its bind geometry");
    rigid.front().state.set_local_transform(2, {.translation = {6, 0, 0}});
    renderer.reset_history();
    check(render(device, renderer, rigid_frame, camera, lights, rigid) == clear,
          "a single-joint caster must move its ray geometry with the joint");
    auto twin_frame = renderer.make_frame_resources(6);
    std::array copies{skinned.front(), skinned.front()};
    copies[1].state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{100, 0, 0});
    renderer.reset_history();
    check(render(device, renderer, twin_frame, camera, lights, copies) == single,
          "an off-camera duplicate preserves the nearby caster shadow");
    copies[0].state.set_local_transform(2, {.translation = {6, 0, 0}});
    renderer.reset_history();
    check(render(device, renderer, twin_frame, camera, lights, copies) == clear,
          "splitting a shared pose updates only the moved caster");
    copies[0].state.set_local_transform(2, {});
    renderer.reset_history();
    check(render(device, renderer, twin_frame, camera, lights, copies) == single,
          "rejoining a shared pose restores the shadow");

    // Add a non-casting, raster-hidden draw. Its insertion may reorder both
    // casters, which share a bind mesh but require two independent BLASes.
    auto addresses = [&] {
        std::vector<vk::DeviceAddress> result;
        for (auto const &slot : skin_frame.skinned_geometry)
            if (slot.mesh)
                result.push_back(slot.mesh->acceleration_structure_address());
        std::ranges::sort(result);
        return result;
    };
    auto const original_addresses = addresses();
    auto spacer = draws.front();
    spacer.state.casts_shadow = false;
    spacer.state.view_visible = false;
    for (auto const &reordered :
         {std::array{spacer, skinned.front()}, std::array{skinned.front(), spacer}}) {
        renderer.reset_history();
        auto const image = render(device, renderer, skin_frame, camera, lights, reordered);
        check(addresses() == original_addresses && image[center] == occluded[center],
              "inserting a static draw must preserve dynamic BLASes and the hidden caster shadow");
    }
    renderer.reset_history();

    // Updated BLASes in two reused slots must reproduce a fresh build, including large
    // deformations, two independent casters in one batch, and returning to an earlier pose.
    auto second_slot = renderer.make_frame_resources(3);
    std::array slots{&skin_frame, &second_slot};
    std::array const poses{glm::vec2{6, -6}, glm::vec2{0, -6}, glm::vec2{6, 0},
                           glm::vec2{0, 0},  glm::vec2{6, -6}, glm::vec2{6, 0}};
    for (std::size_t i = 0; i < poses.size(); ++i) {
        skinned.front().state.set_local_transform(2, {.translation = {poses[i].x, 0, 0}});
        skinned.front().state.set_local_transform(4, {.translation = {poses[i].y, 0, 0}});
        renderer.reset_history();
        auto const updated =
            render(device, renderer, *slots[i % slots.size()], camera, lights, skinned);
        auto fresh = renderer.make_frame_resources(3);
        renderer.reset_history();
        check(updated == render(device, renderer, fresh, camera, lights, skinned),
              "batched skinned updates must match freshly built geometry and shadows");
    }

    lc1::GraphicsSettings quality;
    quality.msaa = static_cast<std::uint32_t>(samples);
    auto const high = quality;
    renderer.apply_settings(high);
    auto const high_pixels = render(device, renderer, skin_frame, camera, lights, skinned);
    quality.shadows = false;
    quality.ddgi = false;
    renderer.apply_settings(quality);
    auto low_frame = renderer.make_frame_resources(3);
    auto const low_pixels = render(device, renderer, low_frame, camera, lights, skinned);
    // Compare real raster vertex fetch with a CPU-deformed reference in both directions.
    // Multiple poses use the same frame slot, while the two meshes share the bind buffer.
    auto visible = skinned;
    visible.front().state.use_view_indices = false;
    for (float displacement : {-0.75F, 0.25F}) {
        auto &pose = visible.front().state;
        pose.set_local_transform(2,
                                 {.translation = {displacement, 0, 0}, .scale = {1, 0.75F, 1.25F}});
        pose.set_local_transform(4, {.translation = {1, 0, -0.5F}});
        auto const pixels = render(device, renderer, low_frame, camera, lights, visible);
        auto const &bindings = moving_patch.skins();
        lc1::scene::GpuModel baked{device,
                                   lc1::scene::ModelDefinition::Source{
                                       {{floor, face},
                                        {pose.skin_vertices(bindings[0]), face},
                                        {pose.skin_vertices(bindings[1]), face}},
                                       {{.mesh_index = 0}, {.mesh_index = 1}, {.mesh_index = 2}}}};
        std::array reference{lc1::scene::Model{.asset = &baked, .material = &material}};
        check(pixels != low_pixels &&
                  pixels == render(device, renderer, low_frame, camera, lights, reference),
              "raster-only skinning must match CPU-deformed geometry across poses");
        renderer.apply_settings(high);
        renderer.reset_history();
        auto const traced = render(device, renderer, skin_frame, camera, lights, visible);
        renderer.reset_history();
        auto baked_frame = renderer.make_frame_resources(3);
        check(traced == render(device, renderer, baked_frame, camera, lights, reference),
              "compute-skinned surfaces and ray shadows must match CPU-deformed geometry");
        renderer.apply_settings(quality);
    }
    check(!std::ranges::equal(low_pixels, high_pixels),
          "shadow switch must change shadowed pixels");
    check(std::ranges::empty(low_frame.ray_scene.draw_indices()),
          "no ray consumers must skip TLAS population");
    check(!low_frame.attachments->scene_surface && !low_frame.attachments->shadow_visibility,
          "no ray consumers must skip surface and shadow attachments");
    check(low_pixels == render(device, renderer, skin_frame, camera, lights, skinned) &&
              skin_frame.skinned_geometry.empty() && !skin_frame.attachments->scene_surface &&
              !skin_frame.attachments->shadow_visibility &&
              skin_frame.ray_scene.draw_indices().empty(),
          "disabling rays on a used slot releases ray-only resources and preserves raster pixels");
    skinned.front().state.set_local_transform(2, {.translation = {0.4F, 0, 0}});
    render(device, renderer, low_frame, camera, lights, skinned);
    renderer.apply_settings(high);
    auto const restored = render(device, renderer, low_frame, camera, lights, skinned);
    auto fresh_quality = renderer.make_frame_resources(3);
    renderer.reset_history();
    check(restored == render(device, renderer, fresh_quality, camera, lights, skinned),
          "enabling ray queries after untraced deformation must match a fresh build");
    quality.render_scale = 0.5F;
    quality.msaa = 1;
    renderer.apply_settings(quality);
    render(device, renderer, low_frame, camera, lights, skinned);
    check(low_frame.attachments->hdr->extent() == vk::Extent2D{32, 32},
          "render scale must change internal resolution");
    renderer.apply_settings(high);
    auto const full = render(device, renderer, low_frame, camera, lights, skinned);
    renderer.reset_history();
    check(full == render(device, renderer, fresh_quality, camera, lights, skinned),
          "restoring resolution and MSAA must restore pixels");
    quality = high;
    quality.shadow_filter = false;
    renderer.apply_settings(quality);
    render(device, renderer, low_frame, camera, lights, skinned);
    quality.shadows = false;
    quality.gi_rays = 16;
    quality.gi_update_divisor = 4;
    renderer.apply_settings(quality);
    render(device, renderer, low_frame, camera, lights, skinned, {64, 64}, true);
    render(device, renderer, low_frame, camera, lights, skinned, {64, 64}, true);
    check(low_frame.attachments->scene_surface && low_frame.ddgi_rays,
          "DDGI must work independently of shadows");
    renderer.apply_settings(high);

    // An excluded draw before a caster must leave the original draw index intact for DDGI.
    lc1::RayQueryScene isolated{device, 2};
    std::array sparse_draws{lc1::DrawItem{.mesh = &mesh.meshes().front(), .casts_shadow = false},
                            lc1::DrawItem{.mesh = &mesh.meshes().front(), .outside_view = true}};
    lc1::one_time_submit(
        device, [&](lc1::CommandBuffer &cmd) { isolated.update(cmd.raii(), sparse_draws); });
    check(std::ranges::equal(isolated.draw_indices(), std::array{1U}),
          "ray scene retains an off-camera caster's original draw index without a shadow pass");

    // Read the actual ID and accumulated length written by visibility and temporal resolve.
    // A translation along the ground plane keeps the sampled world position fixed: only
    // the receiver's motion flag should reject this otherwise reusable history.
    constexpr vk::Extent2D extent{64, 64};
    // Seed one known receiver so the motion check is independent of earlier scene draw order.
    draws[0].state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{-0.25F, 0, 0});
    render(device, renderer, normal_frame, camera, lights, draws, extent);
    normal_frame.attachments->shadow_visibility.emplace(
        device, vk::Format::eR32G32B32A32Uint, extent, 1, vk::SampleCountFlagBits::e1,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eTransferSrc,
        vk::ImageAspectFlagBits::eColor);
    normal_frame.attachments->scene_surface.emplace(
        device, vk::Format::eR32G32B32A32Sfloat, extent, 1, vk::SampleCountFlagBits::e1,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eTransferSrc,
        vk::ImageAspectFlagBits::eColor);
    lc1::GpuImage target{device,
                         vk::Format::eR8G8B8A8Unorm,
                         extent,
                         1,
                         vk::SampleCountFlagBits::e1,
                         vk::ImageUsageFlagBits::eColorAttachment,
                         vk::ImageAspectFlagBits::eColor};
    lc1::scene::Scene receiver_scene;
    receiver_scene.add_light(lights.front());
    auto *receiver = receiver_scene.add_model(draws.front());
    std::array<glm::uvec4, 3> pixels{};
    auto readback = device.allocator().createBuffer(
        {.size = sizeof(pixels), .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    auto check_receiver = [&](float x, std::uint32_t moving, std::uint32_t expected_length,
                              std::uint32_t expected_id = 1) {
        receiver->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{x, 0, 0});
        lc1::RenderGraph graph;
        renderer.add_passes(graph, normal_frame, {&target.view(), extent}, receiver_scene, camera);
        auto read_pixel = [&](std::size_t index) {
            return [&, index](lc1::CommandBuffer &wrapped) {
                auto const &commands = wrapped.raii();
                auto const &visibility = index == 2 ? *normal_frame.attachments->scene_surface
                                                    : *normal_frame.attachments->shadow_visibility;
                visibility.transition_layout(commands, vk::ImageLayout::eShaderReadOnlyOptimal,
                                             vk::ImageLayout::eTransferSrcOptimal,
                                             vk::PipelineStageFlagBits2::eFragmentShader |
                                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                             vk::AccessFlagBits2::eShaderSampledRead |
                                                 vk::AccessFlagBits2::eColorAttachmentWrite,
                                             vk::PipelineStageFlagBits2::eCopy,
                                             vk::AccessFlagBits2::eTransferRead);
                commands.copyImageToBuffer(
                    *visibility.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                    vk::BufferImageCopy{
                        .bufferOffset = index * sizeof(glm::uvec4),
                        .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                             .layerCount = 1},
                        .imageOffset = {32, 32, 0},
                        .imageExtent = {1, 1, 1}});
                visibility.transition_layout(
                    commands, vk::ImageLayout::eTransferSrcOptimal,
                    vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                    vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eFragmentShader,
                    vk::AccessFlagBits2::eShaderSampledRead);
            };
        };
        // Both readers are registered after the spatial filter that overwrites the raw pixels.
        graph.add_pass("Read filtered pixel", {"shadow.filtered_visibility"}, {}, read_pixel(1));
        graph.add_pass("Read raw pixel", {"shadow.raw_visibility"}, {}, read_pixel(0));
        graph.add_pass("Read receiver surface", {"scene.surface"}, {}, read_pixel(2));
        if (auto compiled = graph.compile(); !compiled)
            throw std::runtime_error(compiled.error());
        lc1::one_time_submit(device, [&](lc1::CommandBuffer &wrapped) {
            auto const &commands = wrapped.raii();
            target.transition_layout(commands, vk::ImageLayout::eUndefined,
                                     vk::ImageLayout::eColorAttachmentOptimal,
                                     vk::PipelineStageFlagBits2::eNone, {},
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite);
            graph.execute(wrapped);
            vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                             .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                             .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                             .dstAccessMask = vk::AccessFlagBits2::eHostRead};
            commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
        });
        readback.getAllocation().copyToMemory(0, pixels.data(), sizeof(pixels));
        check((pixels[0].z >> 16) == expected_id && (pixels[1].z >> 16) == expected_id,
              "raw and filtered visibility must identify the first nearest receiver");
        if (pixels[0].w != moving || pixels[1].w != expected_length)
            throw std::runtime_error(std::format(
                "receiver at x={} expected raw motion {} and filtered length {}, read {} and {}", x,
                moving, expected_length, pixels[0].w, pixels[1].w));
    };
    check_receiver(0.0F, 1, 1);
    check_receiver(0.0F, 0, 2);
    check_receiver(0.25F, 1, 1);
    check_receiver(0.25F, 0, 2);
    // A new world may share the same mesh, transform and lights as the previous world.
    renderer.reset_history();
    check_receiver(0.25F, 1, 1);
    check_receiver(0.25F, 0, 2);

    auto const first_normal = pixels[2].w;

    // Equal-depth receivers keep the first draw's ID, including after history resets.
    auto *coplanar = receiver_scene.add_model(*receiver);
    renderer.reset_history();
    check_receiver(0.25F, 1, 1);
    check_receiver(0.25F, 0, 2);
    receiver_scene.remove_model(coplanar);

    // Coplanar primitives within one mesh must also retain the first normal.
    std::vector<lc1::Vertex> overlapping_vertices{vertices.begin(), vertices.end()};
    overlapping_vertices.insert(overlapping_vertices.end(), vertices.begin(), vertices.end());
    for (std::size_t i = vertices.size(); i < overlapping_vertices.size(); ++i)
        overlapping_vertices[i].normal = {0.6F, 0.8F, 0};
    std::vector<std::uint32_t> overlapping_indices{indices.begin(), indices.end()};
    for (auto index : indices)
        overlapping_indices.push_back(index + vertices.size());
    lc1::scene::GpuModel overlapping_mesh{
        lc1::GpuMesh{device, std::span<lc1::Vertex const>{overlapping_vertices},
                     std::span<std::uint32_t const>{overlapping_indices}}};
    receiver->asset = &overlapping_mesh;
    receiver->state = lc1::scene::ModelState{overlapping_mesh.definition()};
    renderer.reset_history();
    check_receiver(0.25F, 1, 1);
    check(pixels[2].w == first_normal,
          "coplanar triangles must retain the first primitive's surface normal");

    // The far plane equals the clear depth and must not become a visible receiver.
    std::array const far_vertices{
        lc1::Vertex{.position = {-2, -2, -2}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {2, -2, -2}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {2, 2, -2}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-2, 2, -2}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    lc1::scene::GpuModel far_mesh{lc1::GpuMesh{device, std::span<lc1::Vertex const>{far_vertices},
                                               std::span<std::uint32_t const>{indices}}};
    receiver->asset = &far_mesh;
    receiver->state = lc1::scene::ModelState{far_mesh.definition()};
    camera = lc1::scene::FpsCamera{};
    camera.set_znear(1);
    camera.set_zfar(2);
    renderer.reset_history();
    check_receiver(0, 0, 1, 0);
    device.wait_idle();
}

} // namespace

int main()
{
    try {
        lc1::VulkanLoader loader;
        lc1::Window window{64, 64, "shadow path GPU tests"};
        glfwHideWindow(window.handle());
        auto extensions = window.required_instance_extensions();
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
        lc1::Instance instance{loader, std::move(extensions), {"VK_LAYER_KHRONOS_validation"}};
        instance.setup_debug_messenger();
        lc1::Surface surface{instance, window};
        auto device = lc1::test::make_render_device(instance, *surface.raii());
        exercise(device, vk::SampleCountFlagBits::e1);
        auto const samples = std::min(device.max_sample_count(), vk::SampleCountFlagBits::e4);
        if (samples != vk::SampleCountFlagBits::e1)
            exercise(device, samples);
        std::cout
            << "ray-query empty frames, caster changes, frame slots, resize and rendering passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
