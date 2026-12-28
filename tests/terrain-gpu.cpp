#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/continent/view.hpp"
#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/image.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/surface.hpp"
#include "pbr/capture.hpp"
#include "render-device.hpp"
#include "support/check.hpp"
#include "support/valley.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <string_view>
#include <thread>

namespace tests {
void terrain_benchmark(lc1::Device const &device, lc1::GpuTexture const &white, bool vegetation);
}

int main(int argc, char **argv)
{
    using namespace lc1;
    bool const water_only = argc == 2 && std::string_view{argv[1]} == "--water";
    bool const benchmark = argc == 2 && std::string_view{argv[1]} == "--benchmark";
    bool const vegetation = argc == 2 && std::string_view{argv[1]} == "--vegetation";
    if (argc != 1 && !water_only && !benchmark && !vegetation) {
        std::cerr << "usage: lc1_terrain_gpu_tests [--water | --benchmark | --vegetation]\n";
        return 1;
    }
    VulkanLoader loader;
    Window window{64, 64, "terrain GPU tests"};
    glfwHideWindow(window.handle());
    auto extensions = window.required_instance_extensions();
    extensions.push_back(vk::EXTDebugUtilsExtensionName);
    Instance instance{loader, std::move(extensions), {"VK_LAYER_KHRONOS_validation"}};
    instance.setup_debug_messenger();
    Surface surface{instance, window};
    auto device = test::make_render_device(instance, *surface.raii());
    GpuTexture white{device,
                     Image::load_from_file("runtime/client/assets/textures/prototype-white.png"),
                     TextureColorSpace::Srgb};
    if (benchmark || vegetation) {
        tests::terrain_benchmark(device, white, vegetation);
        return 0;
    }
    {
        Continent const paving{ContinentData{
            .origin = {-16, -16},
            .tile_size = 16,
            .tiles = std::vector(2, std::vector<TileData>(2)),
            .spawn = {},
            .patches = {{{{-8, -8}, {8, 8}}, ContinentSurface::Stone},
                        {{{8, -8}, {16, 8}}, ContinentSurface::Road}},
            .blocks = {},
            .locations = {},
            .roads = {},
        }};
        ContinentView view{device, white, paving};
        // Aim at the specular peak. A black base and flat normal isolate the highlight.
        GpuTexture smooth{
            device, {1, 1}, std::array<std::uint8_t, 4>{255, 0, 0, 255}, TextureColorSpace::Linear};
        GpuTexture rough{device,
                         {1, 1},
                         std::array<std::uint8_t, 4>{255, 255, 0, 255},
                         TextureColorSpace::Linear};
        MaterialInfo ground;
        scene::Scene plaza;
        for (auto draw : view.draw_items()) {
            if (!draw.material || !draw.material->triplanar_scale)
                continue;
            ground = *draw.material;
            draw.material = &ground;
            plaza.add_model(draw);
        }
        ground.parameters.base_color_factor = {0, 0, 0, 1};
        ground.parameters.normal_scale = 0;
        plaza.add_light(scene::Light{.direction = glm::normalize(glm::vec3{0, -1, 3})});
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
        auto frame = renderer.make_frame_resources(plaza.draws().size());
        scene::FpsCamera camera;
        auto highlight = [&](float x) {
            camera.set_position({x, 1, 3.25F});
            camera.look_at({x, 0, .25F});
            return tests::pbr::capture(device, renderer, frame, camera, plaza).center().r;
        };
        ground.metallic_roughness.texture = &rough;
        float const dry = highlight(.25F);
        ground.metallic_roughness.texture = &smooth;
        tests::pbr::near(highlight(.25F), dry, "stone paving ignores the soil roughness map");
        auto damp = std::make_shared<WaterSurface>();
        damp->damp.push_back({.25F, 0, .25F, 1});
        damp->damp.push_back({12, 0, .25F, 1});
        view.sync_water(plaza, damp);
        tests::check(highlight(.25F) > dry,
                     "a receding waterline brightens the specular peak on stone");
        view.sync_water(plaza, {});
        tests::pbr::near(highlight(.25F), dry, "drying restores the original stone finish");

        float const smooth_soil = highlight(-12);
        ground.metallic_roughness.texture = &rough;
        float const grass = highlight(-12);
        tests::check(smooth_soil > grass && smooth_soil > dry,
                     "outside the paving the soil roughness map still controls the highlight");

        // Both the dry map and the unmasked white fallback have unit roughness.
        float const dirt = highlight(12);
        ground.metallic_roughness.texture = nullptr;
        float const reference = highlight(12);
        tests::check(grass > 0 && grass < reference, "dry grass softens the specular peak");
        tests::check(dirt > 0 && dirt < reference, "dry dirt roads soften the specular peak");

        view.sync_water(plaza, damp);
        float const wet = highlight(12);
        ground.metallic_roughness.texture = &rough;
        tests::pbr::near(highlight(12), wet, "a wet bank retains the full specular peak");
        tests::pbr::near(highlight(-12), grass, "nearby water leaves dry grass unchanged");
        view.sync_water(plaza, {});
        tests::pbr::near(highlight(12), dirt, "drying restores the dirt finish");
    }
    Continent const world{ContinentData{
        .origin = {-32, -32},
        .tile_size = 16,
        .tiles = std::vector(4, std::vector<TileData>(4)),
        .spawn = {0, 0, 0},
        .patches = {},
        .blocks =
            {
                {{9, 0, 9}, {11, 9, 11}, ContinentSurface::Stone, true, false, BlockShape::Box, 1},
                {{8, 9, 8},
                 {12, 11, 12},
                 ContinentSurface::Roof,
                 true,
                 false,
                 BlockShape::GableX,
                 1},
            },
        .regions = {{RegionId{1}, "Plain", RegionType::Plain}},
        .locations = {},
        .roads = {},
        .foundations = {{{{9, 9}, {11, 11}}, 0}},
    }};
    ContinentView view{device, white, world};
    scene::Scene scene;
    std::vector<scene::Model *> placements;
    for (auto const &draw : view.draw_items())
        placements.push_back(scene.add_model(draw));
    Terrain terrain;
    auto minimum = [&]() { return placements.front()->asset->meshes().front().bounds()[0].y; };
    tests::check(minimum() == 0, "flat initial mesh");
    terrain.edit(world, {{-1, 0, 2}, {1, 0, 2}, 1.25F, 10});
    view.sync_terrain(scene, terrain, placements);
    tests::check(minimum() < -1, "GPU geometry includes trench");
    terrain.edit(world, {{-1, 0, 2}, {1, 0, 2}, 1.25F, 0, TerrainMaterial::Soil});
    view.sync_terrain(scene, terrain, placements);
    tests::check(minimum() > -0.1F, "backfill replaces trench");
    // Probe the fixture's tower, not the maximum height of overlapping
    // landscape batches whose bounds also include distant mountains.
    auto tower_visible = [&] {
        return std::ranges::any_of(placements, [](auto const *m) {
            if (!m->state.visible || !m->state.local_bounds)
                return false;
            auto const origin = glm::vec3(m->state.world_transform[3]);
            auto const &[lo, hi] = *m->state.local_bounds;
            return origin.x + lo.x <= 10 && origin.x + hi.x >= 10 && origin.z + lo.z <= 10 &&
                   origin.z + hi.z >= 10 && origin.y + hi.y >= 9;
        });
    };
    tests::check(tower_visible(), "tower is present before excavation");
    auto collapsed = terrain;
    collapsed.edit(world, {{10, 0, 10}, {10, -1, 10}, 1.5F, 10});
    view.sync_terrain(scene, collapsed, placements);
    tests::check(!tower_visible(), "undermining the foundation removes the whole tower");
    view.sync_terrain(scene, terrain, placements);
    tests::check(tower_visible(), "restoring a pre-collapse snapshot restores the building");

    // A strip crosses the negative/positive X page boundary. A camera at 45 degrees
    // can see its centre only at the specified height. Unlit water attenuates a white sky.
    {
        scene::Scene pools;
        pools.set_sky(scene::Sky{.color = {1, 1, 1}});
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
        auto frame = renderer.make_frame_resources(8);
        scene::FpsCamera camera;
        auto transmission = [&](float height) {
            camera.set_position({-0.125F, height + 2, 2});
            camera.look_at({-0.125F, height, 0});
            auto const pixel = tests::pbr::capture(device, renderer, frame, camera, pools).center();
            return pixel.r;
        };
        auto covered = [&](float height) { return transmission(height) < 0.95F; };
        auto low = std::make_shared<WaterSurface>();
        for (int x = -2; x <= 1; ++x) {
            low->columns.push_back({x, -16, 0, 0.5F});
            low->exposed.push_back(false);
            low->columns.push_back({x, 0, 0, 0.5F});
            low->exposed.push_back(true);
        }
        view.sync_water(pools, low);
        tests::check(covered(-3.5F) && covered(0.5F) && !covered(1.5F),
                     "separate cave and outdoor pools cover the chunk seam");
        float const shallow = transmission(.5F);
        tests::check(shallow > 0 && shallow < transmission(1.5F),
                     "shallow water transmits the background");
        auto high = std::make_shared<WaterSurface>(*low);
        for (auto &column : high->columns)
            if (column.y == 0)
                column.depth = 2.5F;
        view.sync_water(pools, high);
        view.sync_water(pools, high, 0.5F / HydrologySettings{}.tick_rate);
        tests::check(covered(1.5F) && !covered(0.5F) && covered(-3.5F),
                     "only the rising surface moves through the halfway level");
        view.sync_water(pools, high, 0.5F / HydrologySettings{}.tick_rate);
        tests::check(covered(2.5F) && !covered(1.5F), "water reaches the published level");
        tests::check(transmission(2.5F) > 0 && transmission(2.5F) < shallow,
                     "deeper water transmits less light");
        view.sync_water(pools, {});

        // At time zero the two wave phases coincide for every current.
        // Only entrained air should darken the transmitted white sky.
        auto slope = std::make_shared<WaterSurface>();
        for (int x = -2; x <= 1; ++x)
            for (int z = -2; z <= 2; ++z) {
                slope->columns.push_back({x, 0, z, .5F - .1F * (x + .5F)});
                slope->exposed.push_back(true);
            }
        view.sync_water(pools, slope);
        float const stationary = transmission(.5F);
        auto current = std::make_shared<WaterSurface>(*slope);
        current->velocity.assign(current->columns.size(), glm::vec2{.6F, 0});
        view.sync_water(pools, current);
        tests::check(transmission(.5F) < stationary - .05F,
                     "aerated downhill flow transmits less than the same stationary slope");
        view.sync_water(pools, {});
    }
    // A 45-degree incident ray at (0, .5, 0) would meet the bed at z=-2.
    // Refraction puts the green card at z=-1.25 in view instead. A red card
    // above the water and outside the primary view can appear only by reflection.
    {
        scene::Scene optics;
        optics.set_sky(scene::Sky{.color = {0, 0, 0}});
        std::array const vertices{
            Vertex{.position = {-.6F, -.4F, 0}, .normal = {0, 0, 1}, .uv = {}},
            Vertex{.position = {.6F, -.4F, 0}, .normal = {0, 0, 1}, .uv = {}},
            Vertex{.position = {.6F, .4F, 0}, .normal = {0, 0, 1}, .uv = {}},
            Vertex{.position = {-.6F, .4F, 0}, .normal = {0, 0, 1}, .uv = {}}};
        std::array<std::uint32_t, 6> const indices{0, 1, 2, 0, 2, 3};
        scene::GpuModel card{GpuMesh{device, std::span<Vertex const>{vertices},
                                     std::span<std::uint32_t const>{indices}}};
        MaterialInfo red{.parameters = {.emissive_factor = {8, 0, 0}}};
        MaterialInfo green{.parameters = {.emissive_factor = {0, 4, 0}}};
        auto *above = optics.add_model({.asset = &card, .material = &red});
        above->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, 2.F, -1.5F});
        above->state.local_bounds = card.meshes().front().bounds();
        auto *bed = optics.add_model({.asset = &card, .material = &green});
        bed->state.world_transform =
            glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{0, -1.5F, -1.25F}),
                        -glm::half_pi<float>(), glm::vec3{1, 0, 0});
        scene::FpsCamera camera;
        camera.set_position({0, 2.5F, 2});
        camera.look_at({0, .5F, 0});
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
        GraphicsSettings settings;
        settings.shadows = false;
        settings.ddgi = false;
        renderer.apply_settings(settings);
        auto frame = renderer.make_frame_resources(12);
        auto center = [&] {
            return tests::pbr::capture(device, renderer, frame, camera, optics).center();
        };
        tests::check(glm::length(center()) < .001F,
                     "primary sight line misses both optical targets");
        // The bind pose is at the lake, but the animated card is 3 km away.
        scene::SkinnedMesh skin{
            .node = 0,
            .skin = {.joints = {1, 2}, .inverse_bind_matrices = {glm::mat4{1}, glm::mat4{1}}},
            .vertices = {vertices.begin(), vertices.end()},
            .indices = {indices.begin(), indices.end()},
            .influences = std::vector<scene::VertexInfluences>(
                vertices.size(), {.joints = {0, 1, 0, 0}, .weights = {.5F, .5F, 0, 0}})};
        scene::GpuModel animated{
            device, scene::ModelDefinition::Source{
                        {{skin.vertices, skin.indices}}, {{.mesh_index = 0}, {}, {}}, {}, {skin}}};
        auto *distant = optics.add_model({.asset = &animated, .material = &red});
        distant->state.set_local_transform(1, {.translation = {0, 0, 2999}});
        distant->state.set_local_transform(2, {.translation = {0, 0, 3001}});
        auto lake = std::make_shared<WaterSurface>();
        for (int z = -3; z <= 3; ++z)
            for (int x = -3; x <= 3; ++x) {
                lake->columns.push_back({x, -6, z, 2.F});
                lake->exposed.push_back(true);
            }
        view.sync_water(optics, lake);
        auto const both = center();
        tests::check(both.r > .05F && both.g > .05F && both.b < .001F,
                     "water reflects the red target and refracts the green one");
        tests::check(frame.ray_scene.draw_indices().size() == 2 && frame.skinned_geometry.empty(),
                     "only the reflection and refraction targets are within reach of the lake");
        settings.shadows = true;
        renderer.apply_settings(settings);
        center();
        tests::check(frame.ray_scene.draw_indices().size() == 3,
                     "shadow rays still include the distant caster");
        settings.shadows = false;
        renderer.apply_settings(settings);
        optics.remove_model(distant);
        above->state.visible = false;
        auto const only_bed = center();
        tests::check(only_bed.r < .001F && only_bed.g > .05F,
                     "removing the reflected target leaves refraction intact");
        // The refracted ray exits a ledge of water before reaching the bed.
        // A second interface shortens its path through the absorbing medium.
        auto ledge = std::make_shared<WaterSurface>(*lake);
        for (auto &c : ledge->columns)
            if (c.z <= -2)
                c.depth = .25F;
        view.sync_water(optics, ledge);
        view.sync_water(optics, ledge, 1.F / HydrologySettings{}.tick_rate);
        settings.water_bounces = 1;
        renderer.apply_settings(settings);
        auto const one = center();
        settings.water_bounces = 2;
        renderer.apply_settings(settings);
        auto const two = center();
        tests::check(two.g > one.g + .05F,
                     "second water crossing shortens the submerged optical path");
        view.sync_water(optics, lake);
        view.sync_water(optics, lake, 1.F / HydrologySettings{}.tick_rate);
        above->state.visible = true;
        bed->state.visible = false;
        auto const only_mirror = center();
        tests::check(only_mirror.r > .05F && only_mirror.g < .001F,
                     "removing the submerged target leaves the mirror intact");
        // A uniform diffuse bed under a steady sun should exhibit moving
        // light concentrations even with the camera and water level fixed.
        above->state.visible = false;
        bed->state.visible = true;
        green.parameters = {.base_color_factor = {0, 1, 0, 1}, .metallic_factor = 0};
        bed->state.world_transform =
            glm::scale(glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{0, -.25F, 0}),
                                   -glm::half_pi<float>(), glm::vec3{1, 0, 0}),
                       glm::vec3{6});
        camera.set_position({0, 2.5F, .08F});
        camera.look_at({0, .5F, 0});
        auto *sun = optics.add_light(
            scene::Light{.direction = glm::normalize(glm::vec3{.6F, -1, .3F}), .intensity = 3.F});
        auto sample = [&] { return tests::pbr::capture(device, renderer, frame, camera, optics); };
        auto const first = sample();
        view.sync_water(optics, lake, .73F);
        auto const second = sample();
        float change = 0;
        for (int y = 22; y < 43; ++y)
            for (int x = 22; x < 43; ++x) {
                auto const pixel = y * first.extent.width + x;
                change += std::abs(first.hdr[pixel].g - second.hdr[pixel].g);
            }
        tests::check(change / (21 * 21) > .015F, "sunlit caustics travel across a level bed");
        settings.water_caustics = 0;
        renderer.apply_settings(settings);
        auto const unfocused = sample();
        float contrast = 0;
        for (int y = 22; y < 43; ++y)
            for (int x = 22; x < 43; ++x) {
                auto const pixel = y * first.extent.width + x;
                contrast += std::abs(unfocused.hdr[pixel].g - second.hdr[pixel].g);
            }
        tests::check(contrast / (21 * 21) > .01F,
                     "turning off focusing removes the caustic pattern");
        settings.water_caustics = 1;
        renderer.apply_settings(settings);
        optics.remove_light(sun);
        tests::check(glm::length(center()) < .001F, "caustics cannot illuminate an unlit bed");
        bed->state.visible = false;
        above->state.visible = true;
        // From below, the incidence angle exceeds the water-air critical
        // angle. The submerged red card must replace the blue sky entirely.
        optics.set_sky(scene::Sky{.color = {0, 0, 1}});
        camera.set_position({0, -.5F, 2});
        camera.look_at({0, .5F, 0});
        above->state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{0, -.5F, -2});
        // Both the incident and reflected path now attenuate red light.
        red.parameters.emissive_factor.r = 64;
        auto const internal = center();
        tests::check(internal.r > 0.1F && internal.b < .001F,
                     "underwater total internal reflection excludes the sky");
        view.sync_water(optics, {});
        auto const clear = center();
        tests::check(clear.b > .99F && clear.r < .001F, "draining water restores the sky");
    }
    // At this distance a pixel spans several columns. Even where the bed
    // drops sharply, unlit water cannot amplify a uniform white background.
    {
        scene::Scene pools;
        pools.set_sky(scene::Sky{.color = {1, 1, 1}});
        auto strip = std::make_shared<WaterSurface>();
        for (int x = -24; x < 24; ++x)
            for (int z = -12; z < 12; ++z) {
                int const bed = (x / 2 + z / 3) % 2 == 0 ? 0 : -8;
                strip->columns.push_back({x, bed, z, .125F - bed * .25F});
                strip->exposed.push_back(true);
            }
        view.sync_water(pools, strip);
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e4};
        auto frame = renderer.make_frame_resources(8);
        scene::FpsCamera camera;
        camera.set_position({3, 24, 45});
        camera.set_zfar(128000);
        camera.look_at({0, .125F, 0});
        auto const image = tests::pbr::capture(device, renderer, frame, camera, pools);
        bool attenuated = false;
        for (auto const &pixel : image.hdr) {
            tests::check(pixel.r <= 1.001F && pixel.g <= 1.001F && pixel.b <= 1.001F,
                         std::format("distant water amplified sky to {}, {}, {}", pixel.r, pixel.g,
                                     pixel.b));
            attenuated |= pixel.r < .95F;
        }
        tests::check(attenuated, "distant water covers samples");
        view.sync_water(pools, {});
    }
    {
        auto tiles = std::vector(4, std::vector<TileData>(4));
        tiles[2][2].water_depth = 2;
        Continent lake{ContinentData{.origin = {-32, -32},
                                     .tile_size = 16,
                                     .tiles = std::move(tiles),
                                     .spawn = {},
                                     .patches = {},
                                     .blocks = {},
                                     .locations = {},
                                     .roads = {}}};
        ContinentView shore{device, white, lake};
        scene::Scene pool;
        pool.set_sky(scene::Sky{.color = {1, 1, 1}});
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
        auto frame = renderer.make_frame_resources(8);
        scene::FpsCamera camera;
        camera.set_position({0, 8, 1});
        camera.look_at({0, 0, 0});
        auto const capture = [&](int depth_mm) {
            auto water = std::make_shared<WaterSurface>();
            water->regional.push_back({depth_mm, 30, -10});
            shore.sync_water(pool, water, .25F);
            return tests::pbr::capture(device, renderer, frame, camera, pool).center().r;
        };
        float const deep = capture(2000);
        float const shallow = capture(400);
        tests::check(deep < shallow && shallow < .99F && capture(0) > .99F,
                     "regional water follows changing depth and exposes a dry bed");
        // A shovel can expose the last few centimetres before the dry node.
        // High absorption makes this thin margin visible against a white sky.
        renderer.apply_settings({.msaa = 1,
                                 .shadows = false,
                                 .ddgi = false,
                                 .water_steps = 0,
                                 .water_absorption = 100,
                                 .water_scattering = 0,
                                 .water_foam = 0});
        auto bank = [&](float x) {
            camera.set_position({x, 4, .25F});
            camera.look_at({x, 0, 0});
            return capture(2000);
        };
        tests::check(bank(15.9F) < .96F && bank(16.1F) > .99F,
                     "the water surface reaches the shoreline without covering dry ground");
        shore.sync_water(pool, {});
    }
    if (water_only) {
        device.wait_idle();
        std::cout << "Water surface GPU tests passed\n";
        return 0;
    }
    Continent const hills{ContinentData{.origin = {-32, -32},
                                        .tile_size = 16,
                                        .tiles = std::vector(4, std::vector<TileData>(4)),
                                        .spawn = {-24, 0, -24},
                                        .patches = {},
                                        .blocks = {},
                                        .locations = {},
                                        .roads = {},
                                        .hills = {{{0, 0}, 16, 8}},
                                        .tunnels = {{{-12, 2, 4}, {12, 2, 4}, 2.25F}}}};
    ContinentView hillside{device, white, hills};
    scene::Scene hill_scene;
    placements.clear();
    for (auto const &draw : hillside.draw_items())
        placements.push_back(hill_scene.add_model(draw));
    hillside.sync_terrain(hill_scene, {}, placements);
    tests::check(minimum() < -0.2F, "generated passage is present before any player edit");
    auto const present = Continent::make_present();
    using Clock = std::chrono::steady_clock;
    auto const full_start = Clock::now();
    {
        // Offline captures deliberately request full detail. Keep this workload
        // on the small prototype, independent of the size of the live continent.
        auto const original = Continent::make_prototype();
        ContinentView full{device, white, original};
        scene::Scene full_scene;
        std::vector<scene::Model *> all;
        for (auto const &draw : full.draw_items())
            all.push_back(full_scene.add_model(draw));
        full.sync_terrain(full_scene, {}, all);
        std::cout << "full terrain ms="
                  << std::chrono::duration<double, std::milli>(Clock::now() - full_start).count()
                  << std::endl;
    }
    ModelResources resources{device, "runtime/client/assets", {}};
    auto const trees = TreeModels::load("runtime/client/presentation/trees.yaml");
    auto const forest = trees.forest(resources);
    for (auto const &[kind, variant] : trees.species) {
        ModelAssetConfig uncut;
        uncut.path = variant.model;
        tests::check(resources.instantiate(uncut, {}).asset ==
                         forest.lods.front().models.at(kind).asset,
                     "the nearest scenery shares each harvestable tree asset");
        scene::Scene stages;
        auto &pose = stages.add_model(resources.instantiate(uncut, {}))->state;
        auto const &definition = pose.definition();
        auto const animation = definition.find_animation(trees.animation);
        tests::check(animation.has_value(), "each tree supplies the fall animation");
        auto check_draws = [&](std::string const &name) {
            pose.select_mesh_variant(name);
            auto const placements = pose.mesh_placements();
            auto const draws = stages.draws();
            tests::check(!draws.empty() && draws.size() == placements.size() &&
                             draws.size() <= stages.draw_count(),
                         "the selected tree fits the scene draw capacity");
            for (std::size_t i = 0; i < draws.size(); ++i) {
                auto const &placement = placements[i];
                auto const *asset = forest.lods.front().models.at(kind).asset;
                tests::check(draws[i].mesh == &asset->meshes()[placement.mesh] &&
                                 draws[i].model_matrix == placement.model_matrix,
                             "each stage reuses the forest geometry at its authored pose");
            }
        };
        for (auto const &name : trees.standing)
            check_draws(name);
        pose.play_animation(*animation, false, Tree::fall_duration * .5F);
        check_draws(trees.falling);
        pose.play_animation(*animation, false, Tree::fall_duration);
        check_draws(trees.stump);
        for (auto const &name : trees.sections)
            check_draws(name);
        check_draws(trees.falling);
    }
    auto const &oak = forest.lods.front().models.at(TreeSpecies::Oak);

    auto const stream_start = Clock::now();
    ContinentView mainland{
        device,
        white,
        present,
        present.spawn(),
        forest,
        BuildingModels::load("runtime/client/presentation/buildings.yaml", present, resources)};
    scene::Scene live;
    placements.clear();
    for (auto const &draw : mainland.draw_items())
        placements.push_back(live.add_model(draw));
    Terrain edits;
    mainland.stream(live, edits, placements, present.spawn());
    std::cout << "initial stream ms="
              << std::chrono::duration<double, std::milli>(Clock::now() - stream_start).count()
              << std::endl;
    // Buildings in this batch have foundations below ground. Inspect only
    // the ground material, whose asset is replaced when the pit changes.
    auto const trench = [](DrawItem const &draw) {
        if (!draw.material || !draw.material->triplanar_scale)
            return false;
        auto const origin = draw.model_matrix[3];
        auto const &[lo, hi] = draw.mesh->bounds();
        return origin.x + lo.x <= 0 && origin.z + lo.z <= 32 && origin.x + hi.x > 0 &&
               origin.z + hi.z >= 32 && lo.y < -0.6F;
    };
    tests::check(std::ranges::none_of(live.draws(), trench), "spawn starts without a pit");
    auto sync = [&](TerrainEdit brush) {
        auto start = Clock::now();
        edits.edit(present, brush);
        auto mid = Clock::now();
        mainland.stream(live, edits, placements, present.spawn());
        auto end = Clock::now();
        std::cout << "edit ms=" << std::chrono::duration<double, std::milli>(mid - start).count()
                  << " mesh sync ms="
                  << std::chrono::duration<double, std::milli>(end - mid).count() << '\n';
    };
    for (int pass = 0; pass < 5; ++pass) {
        sync({{0, 0, 32}, {0, 0, 32}, 0.75F, 5});
        tests::check(std::ranges::any_of(live.draws(), trench),
                     "present terrain includes the edited pit");
        sync({{0, 0, 32}, {0, 0, 32}, 0.75F, 0, TerrainMaterial::Soil});
        tests::check(std::ranges::none_of(live.draws(), trench),
                     "present terrain replaces the filled pit");
    }
    // On the live map a distant low-LOD mesh can contain both the pit and the
    // river bed. Use a level fixture to isolate the excavation and a watchtower.
    {
        Continent const plain{ContinentData{
            .origin = {-16000, -16000},
            .tile_size = 16,
            .tiles = std::vector(2000, std::vector<TileData>(2000)),
            .spawn = {0, 0, 32},
            .patches = {{{{-2, 30}, {2, 34}}, ContinentSurface::Road}},
            .blocks = {{{-81, 0, 9},
                        {-79, 9, 11},
                        ContinentSurface::Stone,
                        true,
                        false,
                        BlockShape::Box,
                        1},
                       {{-129, 0, 9},
                        {-127, 9, 11},
                        ContinentSurface::Stone,
                        true,
                        false,
                        BlockShape::Box,
                        2},
                       {{-0.5F, 0, 36},
                        {0.5F, 6, 37},
                        ContinentSurface::Wood,
                        true,
                        false,
                        BlockShape::TreeTrunk},
                       {{-3, 4, 33.5F},
                        {3, 10, 39.5F},
                        ContinentSurface::Foliage,
                        true,
                        false,
                        BlockShape::TreeCrown}},
            .locations = {},
            .roads = {},
            .anchors = {{"MillWheel", {-128, 2, 10}}},
            .foundations = {{{{-81, 9}, {-79, 11}}, 0},
                            {{{-129, 9}, {-127, 11}}, 0, {"watchtower", 6, 3, 1}}},
        }};
        auto const start = Clock::now();
        ForestModels const fixture{
            .lods = {{10.F, {{TreeSpecies::Oak, oak}}},
                     {100.F, {{TreeSpecies::Oak, forest.lods.back().models.at(TreeSpecies::Oak)}}}},
            .batches = {},
            .understory = forest.understory};
        glm::vec2 const centre{plain.spawn().x, plain.spawn().z};
        std::vector<std::pair<glm::vec3, GpuMesh const *>> shrubs;
        visit_understory(plain, {centre - 20.F, centre + 20.F},
                         [&](Understory kind, glm::vec3 root, float, float) {
                             auto const *asset = fixture.understory.at(kind).asset;
                             shrubs.emplace_back(root, &asset->meshes().front());
                         });
        tests::check(!shrubs.empty(), "the plain has understory near spawn");
        auto buildings =
            BuildingModels::load("runtime/client/presentation/buildings.yaml", plain, resources);
        auto const *watchtower = buildings.buildings.at(2).asset;
        auto const *wheel = buildings.wheel->asset;
        ContinentView region{device, white, plain, plain.spawn(), fixture, std::move(buildings)};
        scene::Scene local;
        std::vector<scene::Model *> fixed;
        for (auto const &draw : region.draw_items())
            fixed.push_back(local.add_model(draw));
        Terrain dug;
        region.stream(local, dug, fixed, plain.spawn());
        region.animate_wildlife(fixed, plain.spawn(), .1F, 12);
        tests::check(std::ranges::any_of(local.draws(),
                                         [&](DrawItem const &draw) {
                                             return draw.mesh == &wheel->meshes().front();
                                         }),
                     "animating wildlife preserves the waterwheel");
        std::cout << "32 km square initial stream ms="
                  << std::chrono::duration<double, std::milli>(Clock::now() - start).count()
                  << std::endl;
        auto pool = std::make_shared<WaterSurface>();
        pool->columns.push_back({0, 0, 0, 1.F});
        pool->exposed.push_back(true);
        auto travel = [&](glm::vec3 position, bool pit, bool tower, bool overview = false) {
            auto const until = Clock::now() + std::chrono::seconds{30};
            auto const eye = position + glm::vec3{0, overview ? 300.F : 0.F, 0};
            while (!region.stream(local, dug, fixed, position, eye)) {
                tests::check(Clock::now() < until, "streamed ground did not follow observer");
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
            region.sync_water(local, pool);
            auto const draws = local.draws();
            tests::check(std::ranges::any_of(
                             draws, [](auto const &draw) { return bool(draw.water.grid); }) ==
                             (position == plain.spawn()),
                         "an unchanged water snapshot follows the observer across the map");
            auto const *expected = position != plain.spawn() ? nullptr
                                   : overview
                                       ? fixture.lods.back().models.at(TreeSpecies::Oak).asset
                                       : oak.asset;
            for (auto const &level : fixture.lods)
                for (auto const &part : level.models.at(TreeSpecies::Oak).state.mesh_placements()) {
                    auto const &mesh = level.models.at(TreeSpecies::Oak).asset->meshes()[part.mesh];
                    auto const count = std::ranges::count_if(draws, [&](auto const &d) {
                        return d.mesh == &mesh &&
                               glm::vec3(d.model_matrix[3]) == glm::vec3{0, 0, 36.5F};
                    });
                    tests::check(
                        count == (level.models.at(TreeSpecies::Oak).asset == expected ? 1 : 0),
                        "a single tree follows zoom, unloading and return at the same root");
                }
            for (auto const &[root, mesh] : shrubs) {
                auto const count = std::ranges::count_if(draws, [&](DrawItem const &draw) {
                    return draw.mesh == mesh && glm::vec3(draw.model_matrix[3]) == root;
                });
                tests::check(
                    count == (position == plain.spawn() ? 1 : 0),
                    "each nearby shrub shares its species mesh across zoom, unload and return");
            }
            tests::check(std::ranges::any_of(draws, trench) == pit,
                         "excavation follows the current terrain snapshot");
            tests::check(std::ranges::any_of(draws,
                                             [](DrawItem const &d) {
                                                 auto const &[lo, hi] = d.mesh->bounds();
                                                 auto const origin = d.model_matrix[3];
                                                 return lo.x + origin.x <= -80 &&
                                                        hi.x + origin.x >= -80 &&
                                                        hi.y + origin.y >= 9;
                                             }) == tower,
                         "streamed structures respect distance and foundation collapse");
            // The second foundation straddles the X=-128 chunk boundary.
            for (auto const &mesh : watchtower->meshes()) {
                auto const instances = std::ranges::count_if(
                    draws, [&](DrawItem const &draw) { return draw.mesh == &mesh; });
                tests::check(
                    instances == (tower ? 1 : 0),
                    "one building model follows its foundation across unload and collapse");
            }
        };
        auto const away = glm::vec3{-15980, 0, 15980};
        dug.edit(plain, {{0, 0, 32}, {0, 0, 32}, .75F, 5});
        travel(plain.spawn(), true, true);
        // Rock across the ten-metre transition from each side, then zoom out.
        for (auto [range, near] :
             {std::pair{10.5F, true}, {12.F, false}, {9.5F, false}, {8.F, true}}) {
            region.stream(local, dug, fixed, plain.spawn(), glm::vec3{0, range, 36.5F});
            auto const &expected = near ? oak : fixture.lods.back().models.at(TreeSpecies::Oak);
            auto const &first_mesh =
                expected.asset->meshes()[expected.state.mesh_placements().front().mesh];
            tests::check(std::ranges::any_of(local.draws(),
                                             [&](auto const &draw) {
                                                 return draw.mesh == &first_mesh &&
                                                        glm::vec3(draw.model_matrix[3]) ==
                                                            glm::vec3{0, 0, 36.5F};
                                             }),
                         "tree detail remains stable across small zoom reversals");
        }
        travel(plain.spawn(), true, true, true);
        travel(plain.spawn(), true, true);
        // Beyond the detailed terrain ring the watchtower must still use the very
        // same textured model, without either dropping it or drawing it twice.
        travel({0, 0, 1400}, false, true);
        travel(away, false, false);
        travel(plain.spawn(), true, true);
        travel(away, false, false);
        dug.edit(plain, {{-80, 0, 10}, {-80, -1, 10}, 1.5F, 10});
        dug.edit(plain, {{-128, 0, 10}, {-128, -1, 10}, 1.5F, 10});
        dug.edit(plain, {{0, 0, 32}, {0, 0, 32}, .75F, 0, TerrainMaterial::Soil});
        travel(plain.spawn(), false, false);
    }
    mainland.set_grass_density(0);
    auto const bare = live.draws().size();
    mainland.set_grass_density(8);
    tests::check(live.draws().size() > bare, "streamed grass responds to density");
    Hydrology water;
    water.load(present, edits, {});
    auto const dry = live.draws().size();
    mainland.sync_water(live, water.surface());
    tests::check(live.draws().size() > dry && std::ranges::any_of(live.draws(),
                                                                  [](auto const &draw) {
                                                                      return draw.water.grid &&
                                                                             !draw.casts_shadow;
                                                                  }),
                 "the regional surface uses the water pass even without local springs");
    // Report the slowest presentation frame of each hydrology interval.
    std::array<double, 20> regional_ms{};
    for (auto &peak : regional_ms) {
        water.update(present, edits, .25F);
        for (int frame = 0; frame < 15; ++frame) {
            auto const start = Clock::now();
            mainland.sync_water(live, water.surface(), 1.F / 60);
            peak = std::max(
                peak, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
    }
    std::ranges::sort(regional_ms);
    std::cout << "regional sync CPU peak per tick median_ms=" << regional_ms[regional_ms.size() / 2]
              << " max_ms=" << regional_ms.back() << std::endl;
    mainland.sync_water(live, {});
    tests::check(live.draws().size() == dry, "regional water detaches with the map");

    auto const valley = tests::valley_fixture();
    ContinentView valley_view{device, white, valley, valley.spawn()};
    scene::Scene river_scene;
    Terrain valley_terrain;
    water.load(valley, valley_terrain, {});
    valley_view.sync_water(river_scene, water.surface());
    tests::check(!river_scene.draws().empty(), "river surface enters the scene");
    std::array<double, 20> water_ms{};
    for (auto &ms : water_ms) {
        water.update(valley, valley_terrain, 1.F / HydrologySettings{}.tick_rate);
        auto const start = Clock::now();
        valley_view.sync_water(river_scene, water.surface(), 1.F / HydrologySettings{}.tick_rate);
        ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    std::ranges::sort(water_ms);
    std::cout << "water sync CPU columns=" << water.surface()->columns.size()
              << " median_ms=" << water_ms[water_ms.size() / 2] << " max_ms=" << water_ms.back()
              << '\n';
    valley_view.sync_water(river_scene, {});
    tests::check(river_scene.draws().empty(),
                 "replacing and draining water leaves no stale surface");

    device.wait_idle();
    std::cout << "Terrain GPU mesh replacement passed\n";
}
