#include "capture.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "tests.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <ranges>
#include <string_view>
#include <thread>

namespace tests::pbr {
void horizon_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(
        device, world, state,
        {.exposure = 2, .bloom_strength = 0.08F, .encoding = lc1::OutputEncoding::Srgb},
        lc1::PlayerId{1});
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    lc1::scene::FpsCamera camera;
    camera.set_zfar(128000.F);
    camera.set_aspect_ratio(1.5F);

    struct View {
        char const *name;
        glm::vec3 eye, target;
        float fov;
    };

    for (auto const &view : std::array{View{"village", {22, 13, 151}, {30, 1, 143.5F}, 65},
                                       View{"roofs", {42, 77, 480}, {0, 6, -53}, 12},
                                       View{"oaks", {5271, 62, -3500}, {5271, 24, -3960}, 13},
                                       View{"city", {40, 210, 1350}, {0, 5, -70}, 22},
                                       View{"forest", {5271, 160, -3500}, {5271, 20, -4300}, 52}}) {
        camera.set_position(view.eye);
        camera.look_at(view.target);
        camera.set_fov_y(view.fov);
        auto const focus =
            glm::vec3{view.eye.x, world.continent().ground_height({view.eye.x, view.eye.z}).value(),
                      view.eye.z};
        state.characters.front().pose.world_transform.position = focus;
        auto settle = [&] {
            auto const start = std::chrono::steady_clock::now();
            while (!presentation.update(0, {.map_focus = focus, .camera_position = view.eye})) {
                check(std::chrono::steady_clock::now() - start < std::chrono::seconds(90),
                      "horizon streaming did not settle");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        };
        settle();
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        std::array<double, 9> samples{};
        Capture image;
        for (int i = -4; i < int(samples.size()); ++i) {
            double ms = 0;
            image = capture(device, renderer, frame, camera, presentation.scene(), {1200, 800},
                            presentation.output(), vk::Format::eR8G8B8A8Unorm, {}, &ms);
            if (i >= 0)
                samples[i] = ms;
        }
        std::ranges::sort(samples);
        check(samples.front() > 0 && std::isfinite(samples.back()), "valid horizon GPU timestamps");
        save_capture(image, std::format("artifacts/horizon-{}.ppm", view.name));
        std::cout << view.name << " draws=" << presentation.scene().draw_count()
                  << " median GPU ms=" << samples[4] << std::endl;
        if (std::string_view{view.name} == "city") {
            // A distant collapse must replace the visible silhouette even without a camera move.
            auto const &land = world.continent();
            auto const area = land.location(lc1::LocationId{1})->bounds;
            std::vector<std::uint32_t> ids;
            float highest = 0;
            for (auto const &[index, f] : std::views::enumerate(land.foundations())) {
                auto const mid = (f.bounds.min + f.bounds.max) * .5F;
                if (!glm::all(glm::greaterThanEqual(mid, area.min)) ||
                    !glm::all(glm::lessThanEqual(mid, area.max)) || f.appearance.model.empty())
                    continue;
                float const height = f.appearance.eaves + f.appearance.rise;
                if (height > highest) {
                    highest = height;
                    ids.clear();
                }
                if (height == highest)
                    ids.push_back(static_cast<std::uint32_t>(index + 1));
            }
            auto skyline = [&] {
                return std::ranges::any_of(
                    presentation.scene().draws(camera.view_projection_matrix()),
                    [&](auto const &draw) {
                        if (draw.outside_view || !draw.material->base_color.texture ||
                            !draw.material->normal.texture ||
                            !draw.material->metallic_roughness.texture)
                            return false;
                        auto const &bounds = draw.mesh->bounds();
                        auto const top = glm::vec3{draw.model_matrix * glm::vec4{bounds[1], 1}};
                        auto const low = glm::vec3{draw.model_matrix * glm::vec4{bounds[0], 1}};
                        return std::abs(top.y - highest) < .01F && low.x < area.max.x &&
                               top.x > area.min.x && low.z < area.max.y && top.z > area.min.y;
                    });
            };
            check(!ids.empty() && skyline(),
                  "distant city retains the highest roof and its PBR maps");
            auto const previous = state.terrain;
            state.terrain.restore_ruins(land, ids);
            settle();
            check(!skyline(), "a collapsed roof disappears from the distant city");
            state.terrain = previous;
            settle();
            check(skyline(), "restoring the city restores its distant skyline");
        }
    }
    // Promote a streamed oak while its original mesh is still resident.
    lc1::Tree oak{.keyid = 1, .definition = {}, .instance = {}};
    for (auto const &tree : state.trees)
        oak.keyid = std::max(oak.keyid, tree.keyid + 1);
    check(lc1::visit_forest(world.continent(), {{5258, -3514}, {5284, -3486}},
                            [&](lc1::LandscapeSite const &site) {
                                auto const p = site.root();
                                oak.definition.landscape = true;
                                oak.definition.trunk_radius = site.radius();
                                oak.definition.yaw = site.a * 2.F * std::numbers::pi_v<float>;
                                oak.definition.scale = site.scale;
                                oak.definition.species = site.species;
                                oak.instance.position = {p.x, p.y, p.z};
                                return true;
                            }),
          "a standing oak is available in the forest");
    auto const root = oak.position();
    auto const eye = root + glm::vec3{4, 3, 6};
    camera.set_position(eye);
    camera.look_at(root + glm::vec3{0, 2.3F, 0});
    camera.set_fov_y(65);
    auto const view = lc1::WorldPresentationInput{.map_focus = root, .camera_position = eye};
    auto settle = [&] {
        auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!presentation.update(0, view)) {
            check(std::chrono::steady_clock::now() < until, "forest change settles");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    settle();
    auto const meshes = [&] {
        std::vector<lc1::GpuMesh const *> result;
        for (auto const &draw : presentation.scene().draws())
            if (glm::distance(glm::vec3{draw.model_matrix[3]}, root) < .001F)
                result.push_back(draw.mesh);
        return result;
    };
    auto const original = meshes();
    check(!original.empty(), "the uncut oak renders at the simulation root");
    auto photograph = [&](std::string const &stage) {
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        auto image = capture(device, renderer, frame, camera, presentation.scene(), {900, 600},
                             presentation.output());
        save_capture(image, "artifacts/wild-oak-" + stage + ".ppm");
    };
    photograph("standing");
    oak.instance.cuts = 1;
    state.trees.push_back(oak);
    state.terrain.sync_tree_roots(state.trees);
    presentation.update(0, view);
    auto const cut = meshes();
    check(!cut.empty() &&
              std::ranges::none_of(
                  cut, [&](auto mesh) { return std::ranges::contains(original, mesh); }),
          "cut model replaces the standing oak immediately");
    settle();
    check(meshes() == cut, "finishing the terrain upload does not duplicate the oak");
    photograph("cut");
    auto &felled = state.trees.back();
    felled.instance.cuts = felled.definition.cuts_required;
    felled.instance.fall_time = lc1::Tree::fall_duration;
    presentation.update(0, view);
    photograph("fallen");
    felled.instance.pruned = true;
    felled.instance.detached = std::array{true, true, true};
    felled.instance.collected = std::array{true, true, true};
    presentation.update(0, view);
    photograph("stump");
    device.wait_idle();
}
} // namespace tests::pbr
