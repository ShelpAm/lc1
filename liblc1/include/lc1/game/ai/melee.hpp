#pragma once
#include "lc1/game/character/character-intent.hpp"

namespace lc1 {
class Character;
class Weapon;
class WorldCollision;

enum class CombatResponse { Fight, Flee, Arrest, Support };

struct MeleeContext {
    float training{};
    glm::vec3 approach{};
    unsigned attackers{};
    bool hold_position{};
    bool nearby_ally{};
    bool charge{};
};

namespace ai {
Gait charge_gait(Character const &actor, float distance);
CharacterIntent melee(Character const &actor, Character const &target, Weapon const *weapon,
                      WorldCollision const &collision, CombatResponse response,
                      MeleeContext context, Character const *leader = nullptr);
} // namespace ai
} // namespace lc1
