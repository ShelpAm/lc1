#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <rfl/DefaultVal.hpp>
#include <utility>
#include <vector>

namespace lc1 {
struct CombatPressure {
    float value{};
    float training{};
};

enum class CombatBehavior { Defensive, Aggressive };
enum class IncomingAttack { Melee, Arrow };
enum class AttackDirection { Overhead, Left, Right, Thrust };

// A committed AI strike survives a save, including already resolved contacts.
// Reach and damage come from the saved loadout, never from the event.
struct MeleeProgress {
    float elapsed;
    bool unarmed;
    std::vector<std::uint32_t> victims;
    rfl::DefaultVal<AttackDirection> direction{AttackDirection::Thrust};
    rfl::DefaultVal<std::vector<unsigned>> mount_victims{};
};
} // namespace lc1

namespace lc1::combat {
// Hysteresis keeps a retreat in effect until the unit has rallied.
constexpr bool routing(bool retreating, float morale, float discipline)
{
    return morale < (retreating ? .55F : .24F - .1F * discipline);
}

// Normalized attack timeline, matching the default Swing clip.
inline constexpr float windup = 0.12F;
inline constexpr float active_end = 0.28F;
inline constexpr float swing_duration = 0.55F;
inline constexpr float cooldown = 2.0F;
inline constexpr float preparation_move_scale = 0.2F;
inline constexpr float grip_height_scale = 1.05F / 1.8F;
inline constexpr float hit_duration = 0.3F;
inline constexpr float death_duration = 0.6F;

// The axe hand follows through toward the feet, then returns during recovery.
inline float axe_lowering(float height, float phase)
{
    return height * 0.15F * std::clamp(phase <= 1 ? phase : 2 - phase, 0.0F, 1.0F);
}

// Local blade endpoint relative to the grip, in units of weapon range.
inline glm::vec3 blade_endpoint(AttackDirection direction, float active_progress)
{
    switch (direction) {
    case AttackDirection::Left:
    case AttackDirection::Right: {
        float const angle = glm::radians(glm::mix(-75.0F, 75.0F, active_progress)) *
                            (direction == AttackDirection::Left ? 1.0F : -1.0F);
        return {std::sin(angle), 0, -std::cos(angle)};
    }
    case AttackDirection::Thrust:
        return {0, 0, -glm::mix(0.25F, 1.0F, active_progress)};
    case AttackDirection::Overhead: {
        float const pitch = glm::radians(glm::mix(25.0F, -180.0F, active_progress));
        return {0, std::cos(pitch), std::sin(pitch)};
    }
    }
    std::unreachable();
}
} // namespace lc1::combat
