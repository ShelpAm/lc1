#pragma once

#include "lc1/game/character/combat.hpp"

#include <glm/glm.hpp>

#include <optional>

namespace lc1 {

enum class Gait { Walk, Run, Sprint };

// One frame of "what does this character want to do". Controllers produce an intent;
// Character resolves it against its own pose, state and gameplay rules. An intent never
// contains velocity, movement speed or an already-applied state change.
//
// This is deliberately a value type with no dependencies beyond GLM: player and AI
// controllers can both fill it in, and Character can apply it without knowing which one
// produced it.
struct CharacterIntent {
    // Desired horizontal direction in world space (x, z). Length <= 1 preserves analog
    // input strength; the character decides the actual speed and collision result.
    glm::vec2 move{};
    // Remaining horizontal distance to the desired stopping point, in metres.
    std::optional<float> remaining_distance{};

    // Absolute world yaw in degrees about +Y. std::nullopt keeps the current body yaw.
    std::optional<float> body_yaw{};

    // Desired horizontal body direction in world space. Applied after body_yaw when both
    // are present. This expresses "face this target" without forcing a controller to
    // duplicate the yaw convention; a zero-length direction keeps the current yaw.
    std::optional<glm::vec3> body_direction{};

    // Absolute look target relative to the body: x is yaw, y is pitch in degrees.
    // std::nullopt keeps the current look target. First person supplies an absolute
    // target every frame; third person only resets it when the view changes.
    std::optional<glm::vec2> look{};

    // Direct views and soldiers holding a front can move independently of their facing.
    bool face_movement = false;

    // Requests, not commands: the character drops an impossible jump or applies the
    // movement rules that fit its current state.
    bool toggle_debug_flight = false;
    float debug_flight_speed = 1;
    float flight_vertical = 0; // -1 descends, +1 ascends; only used during debug flight.
    bool jump = false;
    Gait gait = Gait::Walk;
    bool crouch = false;
    bool toggle_prone = false;
    bool swing_weapon = false;
    bool unarmed = false;
    bool fill_soil = false;
    bool hold_attack = false;
    bool release_attack = false;
    float lob_fraction = 0;
    // No selection until the first deliberate mouse movement; an unselected attack uses Overhead.
    std::optional<AttackDirection> attack_direction{};
    bool point = false;
    glm::vec3 point_direction{0, 0, -1};
    bool nod = false;
    std::optional<GuardDirection> guard{};
    // Nonzero requests a main-hand change before this action.
    std::uint32_t equip_weapon = 0;
    bool engaged{};
    bool in_formation{};
    // No pressure record means free recovery. Formations handle their own recovery.
    std::optional<CombatPressure> pressure{};

    // Shared by authoritative foot movement and local prediction.
    void limit_directional_movement();
};

} // namespace lc1
