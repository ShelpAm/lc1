#include "lc1/game/player/player-character-controller.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {
namespace {
bool finite(glm::vec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

PlayerCharacterController::PlayerCharacterController(PlayerControls const &input) : input_(&input)
{
}

CharacterIntent PlayerCharacterController::direct(CharacterPose const &character,
                                                  glm::vec2 movement, glm::vec2 look_delta,
                                                  std::optional<glm::vec2> restored_angles)
{
    if (!finite(movement) || !finite(look_delta))
        throw Error("invalid player input");
    auto const angles = restored_angles.value_or(
        glm::vec2{character.body_yaw() + character.look_yaw(), character.look_pitch()});
    if (restored_angles && !finite(*restored_angles))
        throw Error("invalid restored look angles");
    float const yaw = angles.x - look_delta.x * look_sensitivity;
    float const pitch = std::clamp(angles.y - look_delta.y * look_sensitivity, -89.0F, 89.0F);
    float const radians = glm::radians(yaw);
    glm::vec3 const heading{-std::sin(radians), 0, -std::cos(radians)};
    auto const right = glm::cross(heading, glm::vec3{0, 1, 0});
    auto const direction = right * movement.x + heading * movement.y;
    return {
        .move = {direction.x, direction.z},
        .body_yaw = yaw,
        .look = glm::vec2{0, pitch},
        .face_movement = false,
    };
}

CharacterIntent PlayerCharacterController::oblique(glm::vec2 movement, glm::vec3 view_heading)
{
    if (!finite(movement))
        throw Error("invalid player movement");
    if (!finite(view_heading))
        throw Error("invalid oblique movement basis");
    double const length =
        std::hypot(static_cast<double>(view_heading.x), static_cast<double>(view_heading.z));
    if (length == 0)
        throw Error("oblique movement basis must have a horizontal direction");
    view_heading = {static_cast<float>(view_heading.x / length), 0,
                    static_cast<float>(view_heading.z / length)};
    auto const right = glm::cross(view_heading, glm::vec3{0, 1, 0});
    auto const direction = right * movement.x + view_heading * movement.y;
    CharacterIntent intent{.move = {direction.x, direction.z}, .face_movement = true};
    if (direction != glm::vec3{})
        intent.look = glm::vec2{};
    return intent;
}

PlayerControls PlayerCharacterController::read_input(GameInputRouter const &input,
                                                     PlayerCharacterInput const &frame,
                                                     bool walking)
{
    auto view = frame;
    if (!view.mouse_enabled)
        view.look_delta = {};
    return {.view = view,
            .movement =
                frame.keyboard_enabled
                    ? glm::vec2{static_cast<float>(input.held(GameAction::MoveRight)) -
                                    static_cast<float>(input.held(GameAction::MoveLeft)),
                                static_cast<float>(input.held(GameAction::MoveForward)) -
                                    static_cast<float>(input.held(GameAction::MoveBackward))}
                    : glm::vec2{},
            .gait = !frame.keyboard_enabled          ? Gait::Walk
                    : input.held(GameAction::Sprint) ? Gait::Sprint
                    : walking                        ? Gait::Walk
                                                     : Gait::Run,
            .crouch = frame.keyboard_enabled && input.held(GameAction::Crouch),
            .toggle_prone = frame.keyboard_enabled && input.pressed(GameAction::ToggleProne),
            .toggle_debug_flight =
                frame.keyboard_enabled && input.pressed(GameAction::ToggleDebugFlight),
            .flight_vertical = frame.keyboard_enabled
                                   ? static_cast<float>(input.held(GameAction::Jump)) -
                                         static_cast<float>(input.held(GameAction::Crouch))
                                   : 0,
            .jump = frame.keyboard_enabled && input.pressed(GameAction::Jump),
            .swing_weapon = frame.mouse_enabled && input.pressed(GameAction::SwingWeapon),
            .secondary_pressed = frame.mouse_enabled && input.pressed(GameAction::SecondaryAction),
            .secondary_held = frame.mouse_enabled && input.held(GameAction::SecondaryAction),
            .hold_attack =
                frame.mouse_enabled && !frame.view_changed && input.held(GameAction::SwingWeapon),
            .release_attack = frame.mouse_enabled && !frame.view_changed &&
                              input.released(GameAction::SwingWeapon),
            .point = frame.mouse_enabled && input.held(GameAction::SwingWeapon),
            .nod = frame.keyboard_enabled && input.pressed(GameAction::Nod),
            .interact = frame.keyboard_enabled && input.pressed(GameAction::Interact),
            .response_index = frame.keyboard_enabled ? response_index(input) : -1};
}

void PlayerCharacterInput::merge_previous(PlayerCharacterInput const &previous)
{
    if (!view_changed) {
        look_delta += previous.look_delta;
        view_changed = previous.view_changed;
        restored_first_person_angles = previous.restored_first_person_angles;
    }
}

glm::vec2 PlayerControls::action_motion() const
{
    if (!view.mouse_enabled || view.view_changed ||
        !(swing_weapon || hold_attack || release_attack || secondary_held))
        return {};
    auto const delta = action_delta.value_or(view.look_delta);
    return std::max(std::abs(delta.x), std::abs(delta.y)) >= 2.F ? delta : glm::vec2{};
}

void PlayerControls::merge_previous(PlayerControls const &previous)
{
    // Capture the first qualifying frame of this press before accumulating camera motion.
    bool const continuing = secondary_held ? previous.secondary_held && !secondary_pressed
                                           : !previous.secondary_held && !swing_weapon;
    auto const first = previous.action_motion();
    action_delta = continuing && !cancel_attack && !view.view_changed && first != glm::vec2{}
                       ? first
                       : action_motion();
    toggle_debug_flight ^= previous.toggle_debug_flight;
    toggle_prone ^= previous.toggle_prone;
    jump |= previous.jump;
    if (!cancel_attack) {
        swing_weapon |= previous.swing_weapon;
        secondary_pressed |= previous.secondary_pressed;
        release_attack |= previous.release_attack;
    }
    if (build && previous.build && build->action == BuildAction::None &&
        previous.build->action != BuildAction::None) {
        bool const held = build->hammer;
        build = previous.build;
        build->hammer = held;
    }
    nod |= previous.nod;
    interact |= previous.interact;
    advance_dialog |= previous.advance_dialog;
    formation_orders.insert(formation_orders.begin(), previous.formation_orders.begin(),
                            previous.formation_orders.end());
    if (!social)
        social = previous.social;
    if (!proportions)
        proportions = previous.proportions;
    if (response_index < 0)
        response_index = previous.response_index;
    view.merge_previous(previous.view);
}

CharacterIntent PlayerCharacterInput::movement_intent(CharacterPose const &pose,
                                                      glm::vec2 movement) const
{
    bool const enabled = keyboard_enabled || mouse_enabled;
    CharacterIntent intent;
    if (mode != ViewMode::Oblique) {
        if (enabled || view_changed || look_delta != glm::vec2{})
            intent = PlayerCharacterController::direct(pose, movement, look_delta,
                                                       view_changed ? restored_first_person_angles
                                                                    : std::nullopt);
    }
    else {
        if (enabled)
            intent = PlayerCharacterController::oblique(movement, view_heading);
        if (view_changed)
            intent.look = glm::vec2{};
    }
    return intent;
}

CharacterIntent PlayerCharacterInput::preview(CharacterPose &pose, glm::vec2 movement) const
{
    auto intent = movement_intent(pose, movement);
    if (intent.body_yaw)
        pose.world_transform.rotation.y = std::remainder(*intent.body_yaw, 360.F);
    if (intent.look) {
        pose.relative_look_yaw = intent.look->x;
        pose.relative_look_pitch = intent.look->y;
    }
    return intent;
}

CharacterIntent PlayerCharacterController::decide(float)
{
    auto const &character = this->character();
    auto const &view = input_->view;
    auto const mouse_enabled = view.mouse_enabled;
    auto const view_changed = view.view_changed;
    auto intent = input_->view.movement_intent(character, input_->movement);
    intent.gait = input_->gait;
    intent.crouch = input_->crouch;
    bool const gestures = character.control_style() == ControlStyle::Gestures;
    intent.toggle_prone = input_->toggle_prone && gestures;
    intent.toggle_debug_flight = input_->toggle_debug_flight;
    intent.debug_flight_speed = input_->debug_flight_speed;
    intent.flight_vertical = input_->flight_vertical;
    intent.jump = input_->jump;
    auto const *weapon = character.loadout().main_hand();
    auto const action = weapon ? weapon->definition().action() : WeaponAction::MeleeAttack;
    intent.fill_soil = !gestures && input_->secondary_pressed && action == WeaponAction::DigTerrain;
    auto const delta = input_->action_motion();
    bool const motion = delta != glm::vec2{};
    bool const horizontal = std::abs(delta.x) > std::abs(delta.y);
    bool const guarding =
        !gestures && mouse_enabled && !view_changed && input_->secondary_held && can_guard(action);
    if (!guarding || input_->secondary_pressed)
        guard_direction_.reset();
    if (guarding) {
        if (!guard_direction_ && motion) {
            if (horizontal)
                guard_direction_ = delta.x < 0 ? GuardDirection::Left : GuardDirection::Right;
            else
                guard_direction_ = delta.y < 0 ? GuardDirection::High : GuardDirection::Low;
        }
        intent.guard = guard_direction_.value_or(GuardDirection::High);
    }
    // A guard drops the windup without releasing it. A committed swing still has to finish.
    if (!gestures && !intent.guard) {
        intent.swing_weapon = input_->swing_weapon || intent.fill_soil;
        intent.hold_attack = input_->hold_attack && mouse_enabled && !view_changed;
        intent.release_attack = input_->release_attack && mouse_enabled;
    }
    if (motion && (intent.swing_weapon || intent.hold_attack || intent.release_attack)) {
        if (horizontal)
            intent.attack_direction = delta.x < 0 ? AttackDirection::Left : AttackDirection::Right;
        else
            intent.attack_direction =
                delta.y < 0 ? AttackDirection::Overhead : AttackDirection::Thrust;
    }
    bool const aiming_bow = character.loadout().ranged();
    if (view.mode == ViewMode::Oblique && aiming_bow &&
        (character.preparing_attack() || intent.swing_weapon)) {
        intent.body_direction = input_->point_direction;
        intent.face_movement = false;
        intent.look = glm::vec2{};
    }
    if (input_->build && input_->build->hammer && view.mode == ViewMode::Oblique &&
        intent.move == glm::vec2{}) {
        auto direction = input_->build->point - character.position();
        direction.y = 0;
        if (glm::length(direction) > .01F)
            intent.body_direction = direction;
    }
    intent.point = input_->point && gestures;
    intent.point_direction = input_->point_direction;
    intent.nod = input_->nod;
    return intent;
}

} // namespace lc1
