#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/view.hpp"
#include "lc1/game/world/environment.hpp"
#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "pbr/capture.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <iostream>
#include <thread>

namespace tests {
using namespace lc1;

void terrain_benchmark(Device const &device, GpuTexture const &white, bool vegetation)
{
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    constexpr auto format = vk::Format::eR8G8B8A8Srgb;
    Renderer renderer{device, {format}, vk::SampleCountFlagBits::e1};
    renderer.cloud_settings().enabled = true;
    ModelResources resources{device, "runtime/client/assets", {}};
    auto const forest =
        TreeModels::load("runtime/client/presentation/trees.yaml").forest(resources);
    {
        constexpr auto version = present_continent_version;
        auto const start = Clock::now();
        auto const continent = Continent::load({"present", version}, "runtime/server");
        auto const map_ms = ms(start);
        auto const initial = Clock::now();
        ContinentView view{device,
                           white,
                           continent,
                           continent.spawn(),
                           forest,
                           BuildingModels::load("runtime/client/presentation/buildings.yaml",
                                                continent, resources)};
        scene::Scene scene;
        std::vector<scene::Model *> placements;
        for (auto const &draw : view.draw_items())
            placements.push_back(scene.add_model(draw));
        Terrain terrain;
        view.stream(scene, terrain, placements, continent.spawn());
        auto const initial_ms = ms(initial);
        Hydrology water;
        water.load(continent, terrain, {});
        Environment environment{
            EnvironmentDefinition::load("runtime/client/presentation/maps.yaml", continent)};
        auto &sun = *scene.add_light(scene::to_light(scene::DirectionalLight{}));
        std::cout << std::format("v{} {}x{} m map_ms={:.2f} initial_stream_ms={:.2f}", version,
                                 continent.columns() * continent.tile_size(),
                                 continent.rows() * continent.tile_size(), map_ms, initial_ms)
                  << std::endl;
        auto visit = [&](std::string_view name, glm::vec3 observer, glm::vec3 eye,
                         glm::vec3 target) {
            auto const begin = Clock::now();
            while (!view.stream(scene, terrain, placements, observer, eye)) {
                check(ms(begin) < 30000, "terrain did not settle");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            view.sync_water(scene, water.surface());
            auto const stream_ms = ms(begin);
            environment.update(9, 0, observer, sun, scene);
            view.animate_wildlife(placements, observer, 0, 9);
            scene::FpsCamera camera;
            camera.set_position(eye);
            camera.set_zfar(128000);
            camera.look_at(target);
            auto const draws = scene.draws();
            std::size_t triangles = 0;
            for (auto const &d : draws)
                triangles += d.mesh->triangle_count();
            auto frame =
                renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
            auto const path = std::format("artifacts/terrain-v{}-{}.ppm", version, name);
            if (vegetation) {
                auto image = pbr::capture(device, renderer, frame, camera, scene, {1920, 1080},
                                          {.exposure = 2.F}, format);
                pbr::save_capture(image, path);
                std::cout << name << " draws=" << draws.size() << " triangles=" << triangles
                          << std::endl;
                return;
            }
            std::array<double, 9> samples{};
            pbr::Capture result;
            for (int i = -3; i < int(samples.size()); ++i) {
                double gpu_ms = 0;
                result = pbr::capture(device, renderer, frame, camera, scene, {1280, 720},
                                      {.exposure = 1.5F}, format, {}, &gpu_ms);
                if (i >= 0)
                    samples[i] = gpu_ms;
            }
            std::ranges::sort(samples);
            pbr::save_capture(result, path);
            std::cout
                << std::format(
                       "{} stream_to_idle_ms={:.2f} draws={} triangles={} gpu_median_ms={:.2f}",
                       name, stream_ms, draws.size(), triangles, samples[samples.size() / 2])
                << std::endl;
        };
        if (vegetation) {
            // Eye-level views of the canopy and ground layer on the shipped map.
            auto habitat = [&](std::string_view name, float x, float z, glm::vec3 eye,
                               float height) {
                glm::vec3 const base{x, continent.exterior({x, z})->height, z};
                visit(name, base, base + eye, base + glm::vec3{0, height, 0});
            };
            habitat("woodland", 352, -3600, {3, 2, 5}, 2.65F);
            habitat("willows", 6397, -4227, {10, 2.8F, 7}, 3.1F);
            habitat("taiga", 256, -11904, {3, 2, 5}, 3.1F);
            habitat("island-pines", 10429, 2695, {6, 2, 9}, 3.3F);
            habitat("scrub", -8825.19F, -1538.28F, {.85F, .78F, 1.54F}, .37F);
            device.wait_idle();
            return;
        }
        // A grazing view over a convex ridge exposes silhouette shading errors.
        auto const crest = continent.exterior({-3040, -11152})->height;
        visit("crest", {-3040, crest, -11152}, {-3040, crest + 2, -11165}, {-3040, crest, -11152});
        visit("gate", continent.spawn(), {0, 1.65F, 32}, {-140, 53, 76});
        visit("south-road", {0, 0, 65}, {36, 48, 115}, {0, 1, 38});
        visit("summit", {-5130, 484, -70}, {-5100, 850, 780}, {-5420, 362, -230});
        visit("divide", {-2932, 1210, -11127}, {-2980, 1400, -11111}, {-5200, 772, -10120});
        visit("snow-ribs", {-3040, crest, -11152}, {-2580, crest + 330, -10260},
              {-3180, crest - 90, -11152});
        visit("dry-canyon", {-11777, 0, -4449}, {-11420, 410, -3940}, {-12150, 45, -4560});
        visit("rift", {4393, 73, -6369}, {5200, 405, -6030}, {4160, 55, -6680});
        visit("caldera", {12898, 360, -4599}, {13000, 850, -4050}, {12898, 295, -4599});
        visit("north-lake", {2548, 50, -12264}, {2620, 1150, -13400}, {2548, 50, -12264});
        visit("west-shore", {-2552, 10, 4506}, {-2080, 1150, 4960}, {-4200, 100, 3250});
        visit("coast", {-16, 0, 1632}, {-48, 46, 1663}, {80, 35, 1454});
        for (auto const &place : continent.locations()) {
            if (place.type != LocationType::Port && place.type != LocationType::Fortress)
                continue;
            auto const p = glm::vec3{place.entrance.x, 0, place.entrance.y};
            visit(place.name, p, p + glm::vec3{18, 27, 53}, p + glm::vec3{0, 5, 0});
        }
        visit("forest", {6937, 0, -3637}, {6937, 1.65F, -3637}, {6920, 5, -3646});
        visit("glade", {6955, 0, -3610}, {6955, 2.5F, -3610}, {6930, 6, -3631});
        visit("canopy", {6937, 0, -3637}, {6969, 30, -3605}, {6937, 2, -3637});
        visit("lake-shore", {2548, 50, -12264}, {2660, 145, -12500}, {2548, 50, -12264});
        visit("return", continent.spawn(), {0, 1.65F, 32}, {-140, 53, 76});
        visit("high-street", {0, 0, -12}, {-1, 2, -9}, {-5, 4, -37});
        visit("southfield", {0, 0, 103}, {5, 3, 96}, {-21, 3, 120});
        visit("confluence", {-3212, 6, -2814}, {-3050, 310, -2660}, {-3212, 6, -2814});
    }
    device.wait_idle();
}
} // namespace tests
