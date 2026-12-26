#pragma once

#include "lc1/game/physics/character-motion.hpp"

namespace lc1 {
// Effective speeds include the character's current stance, mount, attack and stamina limits.
struct PlayerMotion {
    CharacterMotion::State motion{};
    float walk{}, run{}, sprint{};
    float turn_degrees_per_second{};
    bool can_jump{};
    bool can_act{};
};
} // namespace lc1
