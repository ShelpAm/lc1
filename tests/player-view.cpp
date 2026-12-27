#include "lc1/game/player/player-view.hpp"
#include "character-input.hpp"
#include "player-input.hpp"
#include "support/check.hpp"

#include "lc1/game/camera/oblique-camera-controller.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/character/model-config.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/session/save.hpp"
#include "lc1/game/world/character-presentation.hpp"
#include "lc1/scene/model-state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace tests {

bool near(float left, float right)
{
    return std::abs(left - right) < 0.001F;
}

bool near(glm::vec3 left, glm::vec3 right)
{
    return glm::length(left - right) < 0.001F;
}

lc1::Continent make_world(std::vector<lc1::ContinentBlock> blocks = {})
{
    return lc1::Continent{{
        .origin = {-128.0F, -128.0F},
        .tile_size = 128.0F,
        .tiles = std::vector(2, std::vector<lc1::TileData>(2)),
        .spawn = {0.0F, 0.0F, 0.0F},
        .patches = {},
        .blocks = std::move(blocks),
        .regions = {{lc1::RegionId{1}, "Plain", lc1::RegionType::Plain}},
        .locations = {},
        .roads = {},
    }};
}

void update_view(float delta_seconds, lc1::PlayerView &view, lc1::Continent const &world,
                 lc1::Character &player, std::initializer_list<lc1::Key> keys,
                 glm::vec2 look_delta = {})
{
    lc1::InputState devices;
    for (auto key : keys)
        devices.on_key(key, true);
    auto bindings = lc1::default_game_bindings();
    // This fixture requests recenter independently of view-specific Space ownership.
    bindings.push_back(
        {lc1::GameInputContext::Gameplay, lc1::GameAction::RecenterCamera, lc1::Key::Home});
    lc1::GameInputRouter input{bindings, lc1::GameInputContext::Gameplay};
    input.update(devices);
    view.update_view_mode({.toggle_view = input.pressed(lc1::GameAction::ToggleCameraView),
                           .toggle_lock = input.pressed(lc1::GameAction::ToggleCameraLock),
                           .recenter_held = input.held(lc1::GameAction::RecenterCamera)},
                          player);
    auto const intent = resolve_player_input(view, player, input, look_delta, true, true);
    apply_character_intent(player, delta_seconds, world, intent);
    view.update_camera(delta_seconds, player);
}

void shared_position_and_remembered_look()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    check(view.oblique(), "a session starts in the oblique view");
    check(!view.map_focus(), "a locked camera streams around the controlled character");
    check(view.camera().position().y > player.eye_position().y,
          "oblique camera is above the player");

    update_view(0, view, world, player, {lc1::Key::O}, {800, -200});
    check(near(player.body_yaw(), 0.0F) && near(player.look_pitch(), 0.0F),
          "entering first person discards motion collected with the visible cursor");
    check(!view.oblique() && near(view.camera().position(), player.eye_position()),
          "first person uses the same character's eye position");
    update_view(0.1F, view, world, player, {lc1::Key::W}, {800, -200});
    auto const first_person_yaw = player.body_yaw();
    auto const first_person_pitch = player.look_pitch();
    auto const first_person_position = player.position();
    check(!near(first_person_position, world.spawn()),
          "first-person movement advances the character");
    check(near(view.camera().forward(), player.look_direction()),
          "first-person camera tracks mouse look");

    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    update_view(0, view, world, player, {});
    check(near(player.position(), first_person_position),
          "view switching does not teleport the player");
    update_view(0.1F, view, world, player, {lc1::Key::D});
    auto const oblique_position = player.position();
    check(!near(oblique_position, first_person_position),
          "oblique movement continues from that position");
    check(!near(player.body_yaw(), first_person_yaw), "oblique walking turns the body");

    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    update_view(0, view, world, player, {}, {-1200, 600});
    check(near(player.position(), oblique_position),
          "returning to first person preserves world position");
    check(near(player.body_yaw(), first_person_yaw) &&
              near(player.look_pitch(), first_person_pitch),
          "returning to first person restores the previous mouse-look angles");
    check(near(view.camera().position(), player.eye_position()) &&
              near(view.camera().forward(), player.look_direction()),
          "restored first-person camera matches the character pose");
}

void zoom_and_unlock_survive_switching()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    auto const initial_camera = view.camera().position();
    update_view(0.1F, view, world, player, {lc1::Key::Y});
    lc1::InputState pointer;
    pointer.on_scroll({0, 2});
    view.update_pointer(0.1F, pointer, {1000, 700}, false);
    view.update_camera(0.1F, player);
    auto const zoomed_camera = view.camera().position();
    check(!near(initial_camera, zoomed_camera), "wheel input changes oblique zoom");

    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    update_view(0, view, world, player, {});
    glm::vec3 const first_move{3, 0, 1};
    player.move(world, first_move);
    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    update_view(0, view, world, player, {});
    update_view(0.1F, view, world, player, {});
    check(near(view.camera().position(), zoomed_camera + first_move),
          "returning to oblique recenters at the player while preserving zoom");

    auto const recentered_camera = view.camera().position();
    player.move(world, {2, 0, 0});
    update_view(0.1F, view, world, player, {});
    check(near(view.camera().position(), recentered_camera),
          "the unlocked camera remains unlocked");
    update_view(0.1F, view, world, player, {lc1::Key::Home});
    check(near(view.camera().position(), recentered_camera + glm::vec3{2, 0, 0}),
          "holding recenter temporarily follows an unlocked player");
    auto const held_camera = view.camera().position();
    player.move(world, {2, 0, 0});
    update_view(0.1F, view, world, player, {});
    check(near(view.camera().position(), held_camera),
          "releasing recenter restores free camera movement");
    update_view(0.1F, view, world, player, {lc1::Key::Y});
    check(near(view.camera().position(), held_camera + glm::vec3{2, 0, 0}),
          "locking again follows the current player position");
}

void disabled_input_preserves_pose()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    for (int mode = 0; mode < 2; ++mode) {
        bool const oblique = view.oblique();
        auto const position = player.position();
        auto const direction = player.look_direction();
        auto const camera = view.camera().position();
        lc1::InputState devices;
        for (auto key : {lc1::Key::W, lc1::Key::D, lc1::Key::LeftShift, lc1::Key::Y,
                         lc1::Key::Space, lc1::Key::O})
            devices.on_key(key, true);
        lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
        input.update(devices);
        view.update_view_mode({}, player);
        auto const intent = resolve_player_input(view, player, input, {500, 500}, false, false);
        apply_character_intent(player, 0.1F, world, intent);
        view.update_camera(0.1F, player);
        check(view.oblique() == oblique, "an empty camera action frame does not switch views");
        check(near(player.position(), position) && near(player.look_direction(), direction),
              "UI/focus gating prevents player movement and mouse look in either view");
        check(near(view.camera().position(), camera),
              "disabled input cannot zoom or pan the camera");
        if (view.first_person())
            view.toggle(player);
        view.toggle(player);
        update_view(0, view, world, player, {});
    }
}

void independent_capture_gates()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    update_view(0, view, world, player, {});
    lc1::InputState devices;
    devices.on_key(lc1::Key::W, true);
    devices.on_key(lc1::Key::Space, true);
    devices.on_key(lc1::Key::LeftShift, true);
    devices.on_key(lc1::Key::F, true);
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    input.update(devices);
    view.update_view_mode({}, player);
    auto const mouse_only = resolve_player_input(view, player, input, {200, -100}, false, true);
    check(mouse_only.move == glm::vec2{} && mouse_only.gait == lc1::Gait::Walk &&
              !mouse_only.jump && mouse_only.body_yaw && near(*mouse_only.body_yaw, -10),
          "keyboard capture blocks actions while allowing mouse look");
    view.update_view_mode({.recenter_held = true}, player);
    auto const keyboard_only = resolve_player_input(view, player, input, {200, -100}, true, false);
    check(keyboard_only.move != glm::vec2{} && keyboard_only.gait == lc1::Gait::Sprint &&
              keyboard_only.jump && keyboard_only.body_yaw && near(*keyboard_only.body_yaw, 0),
          "mouse capture blocks look while allowing keyboard actions");
}

void pointer_pan_and_recenter_priority()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    update_view(0.1F, view, world, player, {lc1::Key::Y});
    auto const initial = view.camera().position();
    lc1::InputState devices;
    devices.on_cursor_position({0, 350});
    view.update_pointer(0.1F, devices, {1000, 700}, false);
    view.update_camera(0.1F, player);
    check(near(view.camera().position(), initial), "inactive pointer does not cause edge pan");
    view.update_pointer(0.1F, devices, {1000, 700}, true);
    view.update_camera(0.1F, player);
    auto const panned = view.camera().position();
    auto const focus = view.map_focus();
    check(focus && near(focus->x, (panned - initial).x) && near(focus->z, (panned - initial).z),
          "unlocked terrain streaming follows the panned map, not the player");
    check(glm::dot(panned - initial, view.camera().right()) < -1,
          "logical left edge pans left in the view basis");
    for (auto cursor : {glm::vec2{-1, 350}, glm::vec2{1000, 350}, glm::vec2{500, 350}}) {
        devices.on_cursor_position(cursor);
        view.update_pointer(0.1F, devices, {1000, 700}, true);
        view.update_camera(0.1F, player);
        check(near(view.camera().position(), panned),
              "outside coordinates and the content center do not pan");
    }
    devices.on_cursor_position({0, 350});
    view.update_pointer(0.1F, devices, {}, true);
    view.update_camera(0.1F, player);
    check(near(view.camera().position(), panned), "empty viewport cannot cause edge pan");
    player.move(world, {3, 0, 2});
    update_view(0.1F, view, world, player, {lc1::Key::Home});
    auto const recentered = view.camera().position();
    view.update_pointer(0.1F, devices, {1000, 700}, true);
    view.update_camera(0.1F, player);
    check(near(view.camera().position(), recentered), "held recenter takes priority over edge pan");
    auto const centered = view.map_focus();
    check(centered && near(centered->x, player.position().x) &&
              near(centered->z, player.position().z),
          "recentering returns the terrain focus to the player");
    update_view(0.1F, view, world, player, {});
    view.update_pointer(0.1F, devices, {1000, 700}, true);
    view.update_camera(0.1F, player);
    check(!near(view.camera().position(), recentered), "releasing recenter restores edge pan");
}

void long_frame_camera_pan()
{
    lc1::ObliqueCameraController controller{{0, 0, 0}};
    controller.toggle_lock();
    auto const before = controller.center();
    controller.pan(0.5F, {1, 0}, {{-1000, -1000}, {1000, 1000}});
    check(near(glm::distance(before, controller.center()), 48.0F * 0.7F * 0.5F),
          "camera pan consumes the full elapsed time");
}

void first_person_pitch_axes()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    view.toggle(player);
    for (auto const scale : {glm::vec3{1}, glm::vec3{2, 9, 0.5F}}) {
        for (auto const roll : {0.0F, 180.0F}) {
            auto const mount = glm::translate(glm::mat4{1}, player.eye_position()) *
                               glm::rotate(glm::mat4{1}, glm::radians(roll), glm::vec3{0, 0, 1}) *
                               glm::scale(glm::mat4{1}, scale);
            for (auto const pitch : {-30.0F, 0.0F, 30.0F}) {
                player.set_look_angles(0, pitch);
                view.update_camera(0, player, mount);
                check(near(glm::degrees(std::asin(view.camera().forward().y)), pitch) &&
                          near(view.camera().heading(), glm::vec3{0, 0, -1}),
                      "flipped bone up and nonuniform scale cannot invert or distort mouse pitch");
            }
        }
    }
    player.set_look_angles(0, 80);
    auto const pitched_mount = glm::rotate(glm::mat4{1}, glm::radians(30.0F), glm::vec3{1, 0, 0});
    view.update_camera(0, player, pitched_mount);
    check(near(glm::degrees(std::asin(view.camera().forward().y)), 89) &&
              near(view.camera().heading(), glm::vec3{0, 0, -1}),
          "mount pitch plus mouse pitch clamps before crossing the pole and flipping yaw");
}

void villager_eye_forward()
{
    auto const world = make_world();
    auto const save = lc1::Save{"runtime/server/saves/01"};
    auto const &config = save.characters().at(12).model.value();
    auto const model =
        lc1::load_configured_model(config, "runtime/client/assets", lc1::CharacterBody{});
    lc1::scene::ModelState pose{model.definition()};
    lc1::EyeMount const eyes{pose, *model.definition().find_node(config.eyes.value()),
                             config.eyes_offset.value().transform().matrix()};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::CharacterSnapshot actor{};
    lc1::FirstPersonCameraController controller;
    lc1::scene::FpsCamera camera;
    for (float yaw : {0.F, 90.F, -90.F, 180.F}) {
        player.set_body_yaw(yaw);
        actor.pose = player;
        pose.world_transform = player.transform().model_matrix();
        for (std::string_view clip : {"Idle", "Walk", "Slash"}) {
            pose.play_animation(*model.definition().find_animation(clip), false);
            pose.update_animation(.2F);
            actor.moving = clip == "Walk";
            controller.update(camera, actor.pose, eyes.camera_transform(pose, actor));
            check(glm::dot(camera.forward(), player.body_heading()) > .85F,
                  "villager camera faces the same direction as W movement and melee attacks");
        }
    }
}

void steady_first_person()
{
    auto const world = make_world();
    lc1::CharacterSnapshot actor{};
    auto &pose = actor.pose;
    auto const model = lc1::make_character_model(actor.base_body);
    lc1::scene::ModelState instance{model.definition()};
    auto const offset = glm::vec3{0, 0, -.12F};
    lc1::EyeMount const eyes{instance, *model.definition().find_node("Eyes"),
                             glm::translate(glm::mat4{1}, offset)};
    lc1::PlayerView view{world, pose.position()};
    view.toggle(pose);
    auto const update = [&] {
        instance.world_transform = pose.transform().model_matrix();
        view.update_camera(0, pose, eyes.camera_transform(instance, actor));
    };
    update();
    auto const standing = view.camera().position();
    check(near(standing, pose.eye_position() + offset), "standing preserves model eye calibration");

    auto const head = *model.definition().find_node("Head");
    auto turn = instance.local_transforms()[head];
    turn.translation += glm::vec3{.08F, .06F, -.05F};
    turn.rotation = glm::quat{glm::radians(glm::vec3{15, 25, 0})};
    instance.set_local_transform(head, turn);
    update();
    auto const animated = eyes.animated_transform(instance);
    check(animated[3].y > standing.y && !near(-glm::vec3{animated[2]}, pose.look_direction()),
          "the visible head and equipment still move");
    check(near(view.camera().position(), standing) &&
              near(view.camera().forward(), pose.look_direction()),
          "idle head motion cannot move or turn the first-person camera");

    actor.moving = true;
    update();
    auto const step = view.camera().position();
    check(near(step.x, standing.x) && near(step.z, standing.z) && step.y > standing.y &&
              step.y < animated[3].y && near(view.camera().forward(), pose.look_direction()),
          "walking retains only a reduced vertical step without disturbing aim");

    actor.moving = false;
    pose.world_transform.position = {2, 1, -4};
    pose.world_transform.rotation.y = 90;
    pose.body.eye_height -= .3F;
    pose.relative_look_yaw = 10;
    pose.relative_look_pitch = 20;
    update();
    check(near(view.camera().position(), pose.eye_position() + glm::vec3{offset.z, 0, 0}) &&
              near(view.camera().forward(), pose.look_direction()),
          "stopping removes the step and immediately follows posture, body yaw and mouse look");
}

void animated_eye_mount()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    auto const model = lc1::make_character_model(player.body());
    auto const eyes = model.definition().find_node("Eyes");
    check(eyes.has_value() && !model.definition().find_node("Missing"),
          "named eye mount resolves and missing mount names do not");
    check(!model.definition().nodes()[*eyes].mesh_index && model.definition().draw_count() == 2,
          "eye mount adds no drawable geometry");
    lc1::scene::ModelState instance{model.definition()};
    auto const eye_transform = [&] {
        instance.world_transform = player.transform().model_matrix();
        return instance.node_world_matrix(*eyes);
    };
    auto const eye_position = [&] { return glm::vec3{eye_transform()[3]}; };
    check(near(eye_position(), player.eye_position()),
          "default eye mount preserves the configured eye height");
    lc1::PlayerView view{world, player.position()};
    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    auto const clips = model.definition().animations();
    auto const nod = std::ranges::find(clips, "Nod", &lc1::scene::AnimationClip::name);
    check(nod != clips.end(), "character has the nod animation");
    instance.play_animation(static_cast<std::size_t>(nod - clips.begin()), true);
    instance.update_animation(0.3F);
    auto const animated_eye = eye_position();
    check(animated_eye.y < player.eye_position().y && animated_eye.z < player.eye_position().z,
          "nodding moves the eye mount down and forward through its head parent");
    view.update_camera(0, player, eye_transform());
    check(near(view.camera().position(), animated_eye),
          "first person uses the supplied mount position");
    check(near(view.camera().forward(),
               glm::normalize(glm::vec3{eye_transform() * glm::vec4{0, 0, -1, 0}})),
          "first person uses the supplied mount direction");
    player.set_body_yaw(90);
    player.set_look_angles(15, 20);
    player.move(world, {2, 0, 1});
    view.update_camera(0, player, eye_transform());
    check(near(view.camera().position(), eye_position()),
          "mount queries use the current character position and yaw");
    auto const mount_forward = glm::normalize(-glm::vec3{eye_transform()[2]});
    auto const camera_pitch = glm::degrees(std::asin(view.camera().forward().y));
    check(near(camera_pitch - glm::degrees(std::asin(mount_forward.y)), 20) &&
              glm::dot(view.camera().heading(), player.heading()) > 0.9999F,
          "mouse pitch adds twenty degrees upward without applying body yaw twice");
    lc1::ModelConfig config;
    config.eyes_offset.value().translation = std::array<float, 3>{0.1F, 0.2F, -0.3F};
    config.eyes_offset.value().rotation_degrees = std::array<float, 3>{0, 180, 0};
    lc1::validate_model_config(config);
    auto const offset = config.eyes_offset.value().transform().matrix();
    auto const mounted_eye = eye_transform() * offset;
    view.update_camera(0, player, mounted_eye);
    check(near(view.camera().position(),
               glm::vec3{eye_transform() * glm::vec4{0.1F, 0.2F, -0.3F, 1}}),
          "eye offsets use the animated node axes and current character world transform");
    auto const corrected_forward = glm::normalize(-glm::vec3{mounted_eye[2]});
    check(near(glm::degrees(std::asin(view.camera().forward().y)) -
                   glm::degrees(std::asin(corrected_forward.y)),
               20) &&
              glm::dot(view.camera().heading(), -player.heading()) > 0.9999F,
          "eye axis correction changes the base direction without reversing mouse pitch");
    view.update_camera(0, player);
    check(near(view.camera().position(), player.eye_position()),
          "callers without a mount retain the gameplay eye fallback");
    if (view.first_person())
        view.toggle(player);
    view.toggle(player);
    auto const oblique = view.camera().position();
    view.update_camera(0, player, eye_transform());
    check(near(view.camera().position(), oblique),
          "oblique view ignores the animated eye position");
    bool rejected = false;
    try {
        instance.node_world_matrix(model.definition().nodes().size());
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected, "invalid mount indices are rejected");
}

void third_person_follow()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    for (int i = 0; i < 2; ++i) {
        update_view(0, view, world, player, {lc1::Key::O});
        auto const forward = player.heading();
        for (auto key : {lc1::Key::S, lc1::Key::A, lc1::Key::D}) {
            auto const before = player.position();
            update_view(0.05F, view, world, player, {key});
            auto const direction = key == lc1::Key::S ? -forward
                                                      : glm::cross(forward, glm::vec3{0, 1, 0}) *
                                                            (key == lc1::Key::D ? 1.F : -1.F);
            check(near(player.heading(), forward) &&
                      near(glm::normalize(player.position() - before), direction),
                  "backpedaling and strafing preserve facing");
        }
        auto const before = player.position();
        update_view(0.05F, view, world, player, {lc1::Key::W, lc1::Key::LeftAlt}, {1800, -200});
        check(near(glm::dot(view.camera().heading(), forward), 0.F) &&
                  near(player.heading(), forward) && near(player.look_pitch(), 0.F) &&
                  near(player.position() - before, forward * player.run_speed() * 0.05F),
              "free look rotates only the camera while running");
        update_view(0.01F, view, world, player, {});
        auto const alignment = glm::dot(view.camera().heading(), forward);
        check(alignment > 0 && alignment < 1, "free look returns gradually");
        update_view(1.F, view, world, player, {});
        check(near(view.camera().forward(), forward), "free look returns to character aim");
    }
    check(!view.oblique() && !view.first_person(), "third person is a distinct view");
    for (float yaw : {0.F, 90.F, 180.F}) {
        player.set_body_yaw(yaw);
        view.update_camera(0, player);
        auto const center = player.position() + glm::vec3{0, player.body().height * 0.5F, 0};
        check(near(glm::normalize(center - view.camera().position()), player.heading()) &&
                  near(view.camera().forward(), player.heading()),
              "follow camera stays behind the body");
    }
    auto const previous_heading = view.camera().heading();
    update_view(0.1F, view, world, player, {lc1::Key::W}, {1800.0F, 0.0F});
    check(near(glm::dot(previous_heading, view.camera().heading()), 0.0F),
          "mouse input rotates the follow camera by 90 degrees");
    check(near(glm::dot(player.heading(), view.camera().heading()), 1.0F),
          "forward movement uses the follow camera heading from the same frame");
    view.toggle(player);
    check(view.oblique(), "third person cycles back to oblique");
}

void third_person_collision()
{
    auto const world = make_world({
        {{-3, 0, 2}, {3, 5, 2.01F}},
        {{-3, 0, 1}, {3, 5, 1.01F}, lc1::ContinentSurface::Foliage, false},
    });
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    view.toggle(player);
    view.toggle(player);
    auto const center = player.position() + glm::vec3{0, player.body().height * 0.5F, 0};
    check(near(view.camera().position().z, 1.75F),
          "thin wall shortens the camera arm with near-plane clearance");
    check(glm::dot(glm::normalize(center - view.camera().position()), view.camera().forward()) >
              0.9999F,
          "obstructed camera keeps the character centered");
    check(view.camera().position().z > 1.01F, "non-solid decoration does not obstruct the camera");
    auto flying = lc1::CharacterPose{player};
    flying.debug_flying = true;
    view.update_camera(0, flying);
    check(near(glm::distance(view.camera().position(), center), 10.0F),
          "debug flight also bypasses third-person camera collision");
    auto moved = lc1::CharacterPose{player};
    moved.world_transform.position.x = 10;
    view.update_camera(0, moved);
    auto const moved_center = moved.position() + glm::vec3{0, moved.body.height * 0.5F, 0};
    check(near(glm::distance(view.camera().position(), moved_center), 10.0F),
          "camera restores its full arm when the obstruction clears");
    lc1::WorldCollision collision{world};
    auto const ground_hit = collision.camera_fraction({0, 1, 0}, {0, -1, 0}, 0.25F);
    check(ground_hit > 0.32F && ground_hit <= 0.375F,
          "downward camera sweep stops above terrain with clearance");
    auto const roof_world = make_world({{{-3, 2, -3}, {3, 2.01F, 3}}});
    check(near(lc1::WorldCollision{roof_world}.camera_fraction({0, 1, 0}, {0, 4, 0}, 0.25F), 0.25F),
          "camera sweep stops below a thin ceiling");
    check(near(collision.camera_fraction({0, 1, 0}, {0, 1, 4}, 0.25F), 0.4375F),
          "nearest solid obstacle wins over decoration and the far endpoint");
}

void directional_mouse_input()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerControls controls;
    controls.view.mouse_enabled = true;
    lc1::PlayerCharacterController controller{controls};
    controller.possess(player);
    controls.swing_weapon = true;
    controls.view.mode = lc1::ViewMode::Oblique;
    check(!controller.decide(0).body_direction, "stationary oblique attacks preserve facing");
    controls.movement = {1, 0};
    auto const moving = controller.decide(0);
    check(moving.face_movement && moving.move == glm::vec2{1, 0},
          "oblique attacks keep movement steering");
    controls.movement = {};
    controls.view.mode = lc1::ViewMode::ThirdPerson;
    check(controller.decide(0).body_yaw == player.body_yaw(),
          "third-person attacks preserve direct facing");
    controls.view.mode = lc1::ViewMode::Oblique;
    controls.swing_weapon = false;

    using lc1::AttackDirection;
    for (auto const &[delta, direction] : {std::pair{glm::vec2{-10, 1}, AttackDirection::Left},
                                           std::pair{glm::vec2{10, 1}, AttackDirection::Right},
                                           std::pair{glm::vec2{1, -10}, AttackDirection::Overhead},
                                           std::pair{glm::vec2{1, 10}, AttackDirection::Thrust}}) {
        controls.view.look_delta = delta;
        controls.hold_attack = true;
        auto intent = controller.decide(0);
        check(intent.hold_attack && intent.attack_direction == direction,
              "dominant mouse axis selects the four attack directions");
        controls.view.look_delta = {0.1F, -0.1F};
        controls.hold_attack = false;
        controls.release_attack = true;
        intent = controller.decide(0);
        check(intent.release_attack && !intent.attack_direction,
              "mouse jitter does not propose another attack direction");
        controls.release_attack = false;
    }
    controls.view.mouse_enabled = false;
    controls.release_attack = true;
    check(!controller.decide(0).release_attack, "mouse gating suppresses release attacks");
}

void guard_mouse_binding()
{
    using namespace lc1;
    auto const world = make_world();
    Character player{world, {.position = world.spawn()}, {}};
    PlayerView view{world, player.position()};
    Shovel shovel{game::shovel.keyid, {.attack = 0, .range = 2}};
    Character digger{world, {.position = world.spawn()}, {.main_hand = &shovel}};
    InputState devices;
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    devices.on_key(Key::MouseRight, true);
    router.update(devices);
    check(resolve_player_input(view, player, router, {}, false, true).guard == GuardDirection::High,
          "holding right mouse guards even with the keyboard captured");
    auto const fill = resolve_player_input(view, digger, router, {}, true, true);
    check(fill.fill_soil && fill.swing_weapon && !fill.guard, "the shovel still fills on press");
    RangedWeapon bow{game::bow.keyid, {.attack = 10, .range = 20}};
    Character archer{world, {.position = world.spawn()}, {.main_hand = &bow}};
    check(!resolve_player_input(view, archer, router, {}, true, true).guard,
          "a bow cannot block a melee attack");
    devices.begin_frame();
    router.update(devices);
    check(resolve_player_input(view, player, router, {}, true, true).guard &&
              !resolve_player_input(view, digger, router, {}, true, true).swing_weapon,
          "the guard persists while a shovel stroke does not repeat");
    router.update_game(devices, {}, false, true);
    check(!resolve_player_input(view, player, router, {}, true, false).guard,
          "mouse capture cancels an active guard");
    devices.begin_frame();
    router.update_game(devices, {}, false, false);
    check(!resolve_player_input(view, player, router, {}, true, true).guard,
          "returning to gameplay requires a fresh press");
}

void guard_direction_input()
{
    using namespace lc1;
    auto const world = make_world();
    Character player{world, {.position = world.spawn()}, {}};
    PlayerControls input{.view = {.mouse_enabled = true, .mode = ViewMode::ThirdPerson}};
    PlayerCharacterController controller{input};
    player.set_controller(&controller);
    for (auto [delta, direction] : {std::pair{glm::vec2{-10, 1}, GuardDirection::Left},
                                    std::pair{glm::vec2{10, 1}, GuardDirection::Right},
                                    std::pair{glm::vec2{1, -10}, GuardDirection::High},
                                    std::pair{glm::vec2{1, 10}, GuardDirection::Low}}) {
        input.secondary_pressed = input.secondary_held = true;
        input.view.look_delta = {.2F, -.1F};
        player.update(.05F, world);
        check(player.guard() == GuardDirection::High, "a new guard defaults high before selection");
        input.secondary_pressed = false;
        input.view.look_delta = delta;
        player.update(.05F, world);
        check(player.guard() == direction, "the first deliberate motion selects the guard");
        auto const yaw = player.body_yaw();
        input.view.look_delta = -delta;
        player.update(.05F, world);
        check(player.guard() == direction && player.body_yaw() != yaw,
              "opposite mouse movement turns the character without switching guard");
        input.secondary_held = false;
        player.update(.05F, world);
        check(!player.guard(), "releasing right mouse clears the direction");
    }
    input.secondary_pressed = input.secondary_held = true;
    input.view.look_delta = {-8, 0};
    player.update(.05F, world);
    check(player.guard() == GuardDirection::Left, "motion on the press frame selects a direction");
    input.view.look_delta = {8, 0};
    player.update(.05F, world);
    check(player.guard() == GuardDirection::Right,
          "a fresh press between ticks starts a new guard");
}

void guard_attack_priority()
{
    using namespace lc1;
    auto const world = make_world();
    MeleeWeapon sword{game::sword.keyid, {.attack = 10, .range = 1}};
    Character player{world, {.position = world.spawn()}, {.main_hand = &sword}};
    PlayerControls input{
        .view = {.mouse_enabled = true}, .swing_weapon = true, .hold_attack = true};
    PlayerCharacterController controller{input};
    player.set_controller(&controller);
    player.update(combat::windup, world);
    check(player.preparing_attack(), "left mouse starts a windup");
    input.swing_weapon = false;
    input.secondary_held = true;
    player.update(combat::windup, world);
    check(player.guard() && !player.melee().active() && !player.take_melee_sweep(),
          "raising a guard cancels windup without striking");
    input.hold_attack = false;
    input.swing_weapon = input.release_attack = true;
    player.update(combat::windup, world);
    check(player.guard() && !player.melee().active(), "a click cannot attack through a guard");
    input.secondary_held = false;
    player.update(0, world);
    check(!player.guard() && player.melee().active(), "a fresh click can attack after guarding");
    input.swing_weapon = input.release_attack = false;
    input.secondary_held = true;
    player.update(combat::windup, world);
    check(!player.guard() && player.melee().active(), "a committed swing cannot be cancelled");
    player.update(player.melee().duration(), world);
    check(player.guard().has_value(), "a held guard takes effect once the swing finishes");
}

void weapon_mouse_binding()
{
    auto const world = make_world();
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::PlayerView view{world, player.position()};
    lc1::InputState devices;
    lc1::GameInputRouter router{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::MouseLeft, true);
    router.update(devices);
    check(router.pressed(lc1::GameAction::SwingWeapon), "left mouse press requests a swing");
    check(resolve_player_input(view, player, router, {}, false, true).swing_weapon,
          "mouse input produces a weapon swing intent independently of keyboard capture");
    check(!resolve_player_input(view, player, router, {}, true, false).swing_weapon,
          "mouse capture suppresses weapon swing intent");
    devices.begin_frame();
    router.update(devices);
    check(!resolve_player_input(view, player, router, {}, true, true).swing_weapon,
          "holding the mouse produces no repeated swing intent");
    check(resolve_player_input(view, player, router, {}, true, true).hold_attack,
          "holding left mouse prepares an attack");
    check(!router.pressed(lc1::GameAction::SwingWeapon),
          "holding the mouse does not repeat swings");
    devices.on_key(lc1::Key::MouseLeft, false);
    router.update(devices);
    check(resolve_player_input(view, player, router, {}, true, true).release_attack,
          "releasing left mouse requests the prepared attack");
    check(!resolve_player_input(view, player, router, {}, true, false).release_attack,
          "mouse capture cancels the release request");
    devices.begin_frame();
    devices.on_key(lc1::Key::MouseLeft, true);
    router.update(devices);
    check(router.pressed(lc1::GameAction::SwingWeapon), "a fresh click requests another swing");
}

} // namespace tests
