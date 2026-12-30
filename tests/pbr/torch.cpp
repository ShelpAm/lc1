#include "capture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <span>
#include <thread>

namespace tests::pbr {
void torch_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    state.world_hours = 12;
    auto &player = state.characters.front();
    player.main_hand = lc1::game::sword.keyid;
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    // Keep streamed terrain out of the draw-count comparisons below.
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!presentation.update(0, {})) {
        check(std::chrono::steady_clock::now() < deadline, "torch terrain did not settle");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto const capacity = presentation.object_capacity();
    auto const &scene = presentation.scene();
    auto const unlit_draws = scene.draws().size();
    auto const ambient_fires = scene.fires().size();
    auto const unlit = scene.lights();
    auto bearer_light = [&] {
        auto lights = scene.lights();
        auto torch = std::ranges::find_if(lights, [&](auto const &light) {
            return light.type == 3 && !std::ranges::contains(unlit, light);
        });
        check(torch != lights.end(), "the bearer has a sphere light");
        return *torch;
    };
    auto flame = [&] {
        auto fires = scene.fires();
        auto torch = std::ranges::find(fires, lc1::scene::FireKind::Torch, &lc1::scene::Fire::kind);
        check(torch != fires.end(), "equipping and advancing time lights the torch");
        return *torch;
    };
    auto const check_grip = [&](glm::vec3 local, glm::vec3 shaft) {
        auto const &body = presentation.character_model(player.keyid);
        auto const grip =
            body.state.definition().find_node(player.model->weapon_mount.value()).value();
        auto const wrist = body.node_world_matrix(grip);
        auto const &item = presentation.weapon_model(player.keyid)->state.world_transform;
        check(glm::distance(wrist[3], item * glm::vec4{local, 1}) < .001F &&
                  glm::dot(glm::normalize(glm::vec3{wrist[1]}), glm::mat3{item} * shaft) > .999F,
              "the palm follows the handle centre and axis independently of the light direction");
    };
    player.main_hand = lc1::game::torch.keyid;
    presentation.update(0, {});
    check(presentation.object_capacity() == capacity && scene.draws().size() == unlit_draws &&
              scene.fires().size() == ambient_fires,
          "equipping a torch preserves mesh capacity and waits for elapsed emission time");
    check(scene.lights().size() == unlit.size() + 1, "equipped torch enables its bearer light");
    check_grip({}, {0, 1, 0});
    auto const torch_light = bearer_light();
    check(torch_light.color.r > torch_light.color.g && torch_light.color.g > torch_light.color.b,
          "torch emits warm omnidirectional light");
    presentation.update(.13F, {});
    auto const initial = flame();
    check(scene.fires().size() == ambient_fires + 1, "the torch joins the ambient fire sources");
    check(bearer_light().intensity != torch_light.intensity,
          "torch intensity flickers continuously");
    player.pose.world_transform.position.x += .2F;
    presentation.update(1.F / 60, {});
    auto const moved = flame();
    check(moved.position.x > initial.position.x && moved.trail.x < 0,
          "the moving torch stays attached and trails behind the bearer");
    presentation.update(0, {});
    check(flame().trail == moved.trail, "a paused frame preserves the flame trail");
    player.pose.world_transform.position.x -= .2F;
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(capacity);
    lc1::scene::FpsCamera camera;
    // The top third is above this small torch's entire volume. Only the
    // detached sparks can light it, with no bloom, geometry or other emitters.
    lc1::scene::Scene isolated;
    camera.set_position({0, .5F, 2});
    auto spark_frame = renderer.make_frame_resources(1);
    bool spark = false, burning = false;
    for (int i = 0; i <= 100 && !(spark && burning); ++i) {
        isolated.set_fires(
            {{.position = {}, .kind = lc1::scene::FireKind::Torch, .scale = {.25F, .5F, .25F}}},
            i / 20.);
        auto const shot = capture(device, renderer, spark_frame, camera, isolated, {161, 121});
        burning |= std::ranges::any_of(shot.hdr, [](auto pixel) {
            return pixel.r > 1.F && pixel.r > pixel.g && pixel.g > pixel.b;
        });
        auto const sky = std::span{shot.hdr}.first(shot.extent.width * (shot.extent.height / 3));
        spark |= std::ranges::any_of(sky, [](auto pixel) {
            return pixel.r > .5F && pixel.r > pixel.g && pixel.g > pixel.b;
        });
    }
    check(burning, "a hand torch emits warm HDR light");
    check(spark, "a torch sends visible sparks above the flame");
    presentation.update(5.F, {});
    camera.set_position(player.pose.position() + glm::vec3{2, 2, -3});
    camera.look_at(player.pose.position() + glm::vec3{0, 1.3F, 0});
    auto const image = capture(device, renderer, frame, camera, presentation.scene(),
                               {.width = 800, .height = 600}, presentation.output());
    save_capture(image, "artifacts/torch.ppm");
    player.dead = true;
    presentation.update(0, {});
    check(scene.lights().size() == unlit.size(), "death turns off the bearer's torch light");
    check(scene.draws().size() == unlit_draws,
          "extinguishing the torch on death preserves the scene mesh count");
    check(scene.fires().size() == ambient_fires, "death removes the bearer flame");
    player.dead = false;
    presentation.update(.1F, {});
    check(scene.fires().size() == ambient_fires + 1, "reviving the bearer reignites the torch");
    player.main_hand = lc1::game::sword.keyid;
    presentation.update(0, {});
    check(scene.lights().size() == unlit.size() && scene.draws().size() == unlit_draws &&
              scene.fires().size() == ambient_fires,
          "switching away from the torch leaves ambient fires and lights intact");
    player.main_hand = lc1::game::flashlight.keyid;
    player.flashlight_on = true;
    player.pose.relative_look_pitch = 32;
    presentation.update(0, {});
    check_grip({0, 0, -.085F}, {0, 0, -1});
    auto const flashlight_lights = scene.lights();
    check(std::ranges::any_of(
              flashlight_lights,
              [](auto const &light) { return light.type == 2 && light.intensity == 64; }),
          "switching to flashlight restores spotlight parameters on the shared light");
    device.wait_idle();
}
} // namespace tests::pbr
