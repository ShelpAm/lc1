#include "capture.hpp"
#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/scene/lights/point-light.hpp"
#include "lc1/scene/lights/sphere-light.hpp"
#include "lc1/scene/lights/spot-light.hpp"
#include "lc1/tangent-space.hpp"
#include "lc1/vk/resources/gpu-font.hpp"
#include "tests.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <limits>

namespace tests::pbr {
namespace {
lc1::scene::GpuModel make_test_plane(lc1::Device const &device)
{
    std::array const vertices{
        lc1::Vertex{.position = {-10, -10, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        lc1::Vertex{.position = {10, -10, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        lc1::Vertex{.position = {10, 10, 0}, .normal = {0, 0, 1}, .uv = {1, 1}},
        lc1::Vertex{.position = {-10, 10, 0}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
    return lc1::scene::GpuModel{lc1::GpuMesh{device, std::span<lc1::Vertex const>{vertices},
                                             std::span<std::uint32_t const>{indices}}};
}
} // namespace

void world_text_test(lc1::Device const &device)
{
    lc1::GpuFont font{
        device, lc1::text::GlyphAtlas{"runtime/client/assets/fonts/SourceHanSansCN-Regular.otf",
                                      {.codepoints = U"粮铺1一"}}};
    auto mesh = make_test_plane(device);
    lc1::MaterialInfo material;
    lc1::scene::Scene scene;
    auto *board = scene.add_model({.asset = &mesh, .material = &material});
    for (auto samples : {vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4}) {
        lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
        auto frame = renderer.make_frame_resources(1);
        lc1::scene::FpsCamera camera;
        camera.set_zfar(128000);
        // A nearby sign far from the world origin. Move only its dark backing,
        // so the visible lettering must be identical down to the antialiased edges.
        constexpr glm::vec3 center{-5774, 1.4F, -12425.5F};
        camera.set_position(center + glm::vec3{.65F, .22F, 3.25F});
        camera.look_at(center);
        lc1::TextFrameInput text{.font = &font,
                                 .world = {{.text = "粮铺", .center = center, .line_height = .3F}},
                                 .screen = {}};
        auto render = [&] {
            return capture(device, renderer, frame, camera, scene, {192, 128}, {},
                           vk::Format::eR8G8B8A8Unorm, text);
        };
        auto move_board = [&](float z) {
            board->state.world_transform =
                glm::translate(glm::mat4{1}, center + glm::vec3{0, 0, z});
        };
        move_board(-.5F);
        auto const reference = render();
        check(std::ranges::any_of(reference.hdr, [](auto pixel) { return pixel.r > 0; }),
              "the lettering is visible against the unlit board");
        move_board(-.011F);
        check(render().hdr == reference.hdr,
              "a backing 11 mm behind the lettering hides no strokes");
        move_board(.011F);
        check(std::ranges::all_of(render().hdr, [](auto pixel) { return pixel.r == 0; }),
              "a surface in front of the lettering occludes it");

        // Pan across one pixel. At 90 degrees and 4 m, 128 pixels span 8 m.
        // Thin strokes should retain most of their ink at every subpixel position.
        constexpr float pixel_size = 8.F / 128.F;
        board->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 0, -.5F});
        camera.set_fov_y(90);
        for (bool vertical : {false, true}) {
            text.world.front() = {.text = vertical ? "一" : "111",
                                  .center = {0, .5F, 0},
                                  .line_height = font.atlas().line_height_for_em(9 * pixel_size)};
            float low = std::numeric_limits<float>::max(), high = 0;
            for (int i = 0; i < 16; ++i) {
                float const offset = i * pixel_size / 16;
                auto const target = vertical ? glm::vec3{0, offset, 0} : glm::vec3{offset, 0, 0};
                camera.set_position(target + glm::vec3{0, 0, 4});
                camera.look_at(target);
                float ink = 0;
                for (auto color : render().hdr)
                    ink += color.r;
                low = std::min(low, ink);
                high = std::max(high, ink);
            }
            check(low > .75F * high,
                  "subpixel motion preserves at least three quarters of the ink");
        }
    }
}

void cluster_test(lc1::Device const &device)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(2);
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    camera.set_zfar(1000.0F);
    auto mesh = make_test_plane(device);

    lc1::MaterialInfo material;
    material.parameters.metallic_factor = 0;
    lc1::scene::Scene scene;
    scene.add_model({.asset = &mesh, .material = &material});
    // Fill the shadow prefix with lights that cannot reach the plane. The sole
    // contributor must survive both the budget boundary and a partial final mask.
    auto *source = scene.add_light({.position = {0, 0, 1}, .type = 1, .range = 2});
    auto const reference = capture(device, renderer, frame, camera, scene);
    check(reference.center().r > .01F, "reference light reaches the plane");
    std::vector<lc1::scene::SceneLight *> padding;
    for (unsigned i = 0; i < 32; ++i)
        padding.push_back(scene.add_light({.position = {0, 0, 3}, .type = 1, .range = .5F}));
    auto const clustered = capture(device, renderer, frame, camera, scene);
    for (std::size_t i = 0; i < reference.hdr.size(); ++i)
        near(clustered.hdr[i].r, reference.hdr[i].r, "non-shadowed clustered contribution");
    // Move padding behind the camera so the real light owns shadow slot zero.
    // An off-centre blocker exercises viewport Y inversion and mask lookup.
    for (auto *light : padding)
        light->parameters.position.z = 10;
    auto *blocker = scene.add_model({.asset = &mesh, .material = &material});
    blocker->state.world_transform =
        glm::scale(glm::translate(glm::mat4{1}, glm::vec3{.35F, 1.1F, .35F}), glm::vec3{.009F});
    source->parameters = {.position = {.7F, 1.1F, .7F},
                          .type = 3,
                          .radius = .12F,
                          .intensity = .02F,
                          .shadow_sample_count = 8,
                          .range = 1.3F};
    auto shadow = [&](float intensity, unsigned samples) {
        renderer.reset_history();
        source->parameters.intensity = intensity;
        source->parameters.shadow_sample_count = samples;
        return capture(device, renderer, frame, camera, scene, {129, 129});
    };
    auto const dim = shadow(.02F, 8);
    check(dim.hdr == shadow(.02F, 1).hdr, "dim receivers use one disk sample");
    auto const bright = shadow(4, 8);
    check(bright.hdr != shadow(4, 1).hdr, "bright penumbra retains additional samples");
    for (auto *light : padding)
        scene.remove_light(light);
    check(bright.hdr == shadow(4, 8).hdr, "clustered shadows match a single light");
    scene.remove_model(blocker);
    scene.remove_light(source);
    unsigned added = 0;
    for (unsigned count : {10U, 64U, 256U}) {
        for (; added < count; ++added) {
            float const x = (static_cast<int>((added * 7) % 16) - 8) * .35F;
            float const y = (static_cast<int>((added * 13 / 16) % 16) - 8) * .22F;
            scene.add_light(
                {.position = {x, y, .32F}, .type = 1, .intensity = .08F, .range = .72F});
        }
        std::vector<double> cpu, gpu;
        for (int i = 0; i < 24; ++i) {
            double record_ms, gpu_ms;
            auto image = capture(device, renderer, frame, camera, scene, {1200, 800}, {},
                                 vk::Format::eR8G8B8A8Unorm, {}, &gpu_ms, {}, &record_ms);
            if (i >= 5) {
                cpu.push_back(record_ms);
                gpu.push_back(gpu_ms);
            }
            if (i == 23)
                save_capture(image, std::format("artifacts/cluster-{}.ppm", count));
        }
        std::ranges::sort(cpu);
        std::ranges::sort(gpu);
        std::cout << std::format("{} lights CPU record {:.4f} GPU {:.4f} ms", count, cpu[9], gpu[9])
                  << std::endl;
    }
}

void material_tests(lc1::Device const &device, vk::SampleCountFlagBits samples)
{
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
    auto frame = renderer.make_frame_resources(1);
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 4});
    camera.look_at({0, 0, 0});
    camera.set_zfar(1000.0F);
    auto mesh = make_test_plane(device);
    auto const sun = lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.intensity = 1}, .direction = {0, 0, -1}});
    std::array lights{sun};
    auto render_material = [&](lc1::MaterialInfo const &info,
                               std::span<lc1::scene::Light const> active_lights,
                               lc1::OutputSettings settings = {}) {
        auto material = info;
        std::array draws{lc1::scene::Model{.asset = &mesh, .material = &material}};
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
    {
        // An empty field selects the full shader but cannot affect the plane.
        lc1::scene::Scene scene;
        scene.add_light(sun);
        scene.add_model({.asset = &mesh, .material = &info});
        for (bool sample_shading : {true, false}) {
            renderer.apply_settings(
                {.msaa = static_cast<std::uint32_t>(samples), .sample_shading = sample_shading});
            check(renderer.sample_count() == samples,
                  "changing shading frequency keeps MSAA coverage");
            scene.set_water_field(nullptr);
            auto const dry = capture(device, renderer, frame, camera, scene);
            auto field = std::make_shared<lc1::WaterField>();
            field->cells.resize(2);
            scene.set_water_field(field);
            auto const full = capture(device, renderer, frame, camera, scene);
            check(dry.hdr == full.hdr && dry.output == full.output,
                  "empty water field preserves the dry material after resolve");
        }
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
    for (auto light : local_lights) {
        auto const red = [&] { return render_material(info, std::span{&light, 1}).center().r; };
        light.range = 5;
        near(red(), direct.r, "inverse square falloff up to the start of the fade");
        light.range = 4.F / 0.9F;
        near(red(), direct.r * 0.5F, "local light at the midpoint of the fade");
        light.range = 4;
        near(red(), 0, "local light reaches zero at its range");
        light.range = 3;
        near(red(), 0, "local light beyond its range");
    }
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
        lc1::scene::Model{.asset = &mesh, .material = &left},
        lc1::scene::Model{.asset = &mesh, .material = &right},
    };
    draws[0].state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{-0.8F, 0, 0});
    draws[1].state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0.8F, 0, 0});
    for (auto &draw : draws)
        draw.state.casts_shadow = false;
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
    lc1::GpuTexture wrong_space{
        device, {.width = 1, .height = 1}, tilt_pixel, lc1::TextureColorSpace::Srgb};
    lc1::MaterialInfo info;
    info.parameters = {.base_color_factor = {0.45F, 0.3F, 0.18F, 1},
                       .metallic_factor = 0,
                       .roughness_factor = 0.7F};
    std::array lights{lc1::scene::to_light(lc1::scene::DirectionalLight{
        .base = {.intensity = 2}, .direction = glm::normalize(glm::vec3{-0.3F, -0.4F, -1})})};
    auto render = [&](lc1::scene::GpuModel const &geometry, lc1::MaterialInfo const &parameters,
                      glm::mat4 transform = glm::mat4{1}) {
        auto material = parameters;
        std::array draws{lc1::scene::Model{.asset = &geometry, .material = &material}};
        draws.front().state.world_transform = transform;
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
    // The +Z plane uses world XY, matching the fixture's UV tangent frame.
    auto const tilted = render(mesh, info).center();
    info.triplanar_scale = 1;
    auto const projected = render(no_tangents, info).center();
    for (int c = 0; c < 3; ++c)
        near(projected[c], tilted[c], "world projection preserves normal map orientation");
    // The visible face of a convex ridge can share a shading normal with
    // the far slope. A mapped normal can also cross the horizon on its own.
    {
        auto slope = vertices;
        auto terrain = info;
        terrain.normal.texture = nullptr;
        camera.set_position({-4, 0, 1});
        camera.look_at({0, 0, 0});
        auto const face = render(no_tangents, terrain).center().r;
        check(face > 0, "grazing reference face is directly lit");
        for (auto &v : slope)
            v.normal = glm::normalize(glm::vec3{.5F, 0, 1});
        lc1::scene::GpuModel ridge{lc1::GpuMesh{device, slope, indices}};
        near(render(ridge, terrain).center().r, face,
             "visible ridge retains direct light when its smooth normal faces away");
        near(render(no_tangents, info).center().r, face,
             "grazing projected detail cannot cut a dark rim into a lit face");
        camera.set_position({0, 0, 4});
        camera.look_at({0, 0, 0});
    }
    info.triplanar_scale = 0;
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
} // namespace tests::pbr
