#include "capture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace tests::pbr {
void first_person_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    // Changing the observer must exercise the view mask without changing terrain residency.
    auto const focus = state.player(lc1::PlayerId{1}).pose.position();
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e4};
    std::array<std::optional<lc1::FrameResources>, 2> frames;
    for (auto const &actor : state.characters) {
        state.players.at(lc1::PlayerId{1}).character_id = lc1::CharacterId{actor.keyid};
        // The map focus pins the terrain, but character streaming follows the observer.
        // Compare all three views after the same set of placements has loaded.
        auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!presentation.update(0, {.map_focus = focus})) {
            check(std::chrono::steady_clock::now() < deadline, "first-person scene did not settle");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        auto const capacity = presentation.object_capacity();
        auto const complete = presentation.scene().draws();
        presentation.update(0, {.first_person = true, .map_focus = focus});
        auto const concealed = presentation.scene().draws();
        check(complete.size() == concealed.size() && presentation.object_capacity() == capacity,
              "first person retains complete scene and frame capacity");
        lc1::scene::Scene observer;
        observer.add_model(presentation.character_model(actor.keyid));
        auto const body = observer.draws();
        auto const masked = [](auto const &draw) { return draw.view_index_count.has_value(); };
        auto const hidden = [](auto const &draw) { return draw.view_index_count == 0; };
        // Match the actual masked geometry, including each equipped mesh. A count alone
        // cannot distinguish a concealed shield from a missing part of the observer.
        std::vector<std::pair<lc1::GpuMesh const *, std::uint32_t>> expected, actual;
        for (auto const &draw : body)
            if (masked(draw))
                expected.emplace_back(draw.mesh, *draw.view_index_count);
        auto const expect_hidden = [&](std::uint32_t resource) {
            for (auto const &draw : presentation.item_preview(resource, 0, 1).scene.draws())
                expected.emplace_back(draw.mesh, 0);
        };
        auto const head = actor.equipment.find(lc1::EquipmentType::Head);
        if (head != actor.equipment.end() && head->second == lc1::game::iron_helmet.keyid)
            expect_hidden(head->second);
        if (!actor.dead && actor.equipment.contains(lc1::EquipmentType::Shield))
            expect_hidden(lc1::game::shield.keyid);
        for (auto const &draw : concealed) {
            if (masked(draw)) {
                actual.emplace_back(draw.mesh, *draw.view_index_count);
                check(draw.casts_shadow,
                      "view-hidden geometry still casts shadows and contributes to GI");
            }
        }
        check(std::ranges::any_of(body,
                                  [](auto const &draw) {
                                      return draw.view_index_count &&
                                             *draw.view_index_count <
                                                 draw.mesh->triangle_count() * 3;
                                  }) &&
                  !std::ranges::all_of(body, hidden),
              "each imported character hides head triangles and retains body triangles");
        check(std::ranges::is_permutation(actual, expected),
              "only the observer's head geometry, equipped helmet and shield are masked");
        lc1::scene::FpsCamera camera;
        camera.set_zfar(12800);
        camera.set_aspect_ratio(4.0F / 3.0F);
        auto const eye = presentation.observer_eye_transform();
        auto const position = glm::vec3{eye[3]};
        camera.set_position(position);
        camera.look_at(position + glm::normalize(glm::vec3{eye * glm::vec4{0, 0, -1, 0}}));
        auto &frame = frames[actor.keyid % frames.size()];
        if (!frame || frame->objects.indices.size() < capacity)
            frame.emplace(renderer.make_frame_resources(capacity));
        auto const image = capture(device, renderer, *frame, camera, presentation.scene(),
                                   {.width = 800, .height = 600}, presentation.output());
        save_capture(image, std::format("artifacts/first-person-{}.ppm", actor.keyid));
        presentation.update(0, {.map_focus = focus});
        auto const restored = presentation.scene().draws();
        check(restored.size() == complete.size() && presentation.object_capacity() == capacity &&
                  std::ranges::none_of(restored, masked),
              "third person restores all meshes including the observer's helmet and shield");
    }
    device.wait_idle();
}
} // namespace tests::pbr
