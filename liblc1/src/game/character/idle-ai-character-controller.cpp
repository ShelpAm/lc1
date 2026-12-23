#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/party/party.hpp"

namespace lc1 {
CharacterIntent IdleAiCharacterController::decide_behavior(float)
{
    auto const &actor = character();
    if (auto const *party = actor.party(); party && party->raid_zone()) {
        auto const &zone = *party->raid_zone();
        auto const pos = actor.position();
        glm::vec2 home{zone.x - pos.x, zone.z - pos.z};
        if (glm::length(home) > zone.radius * .55F)
            return {.move = glm::normalize(home), .face_movement = true};
    }
    return {};
}
} // namespace lc1
