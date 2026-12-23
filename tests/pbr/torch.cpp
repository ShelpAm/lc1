#include "capture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <thread>

namespace tests::pbr {
void torch_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    // Keep streamed terrain out of the draw-count comparisons below.
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!presentation.update(0, {})) {
        check(std::chrono::steady_clock::now() < deadline, "torch terrain did not settle");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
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
    save_capture(image, "artifacts/torch.ppm");
    auto const burning_particles = presentation.scene().particles().size();
    player.dead = true;
    presentation.update(0, {});
    check(presentation.scene().lights().size() == unlit_lights,
          "death turns off the bearer's torch light");
    check(presentation.scene().draws().size() == unlit_draws,
          "extinguishing the torch on death preserves the scene mesh count");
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
} // namespace tests::pbr
