#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {
DemoAiCharacterController::DemoAiCharacterController(DialogSystem const &dialogs,
                                                     CharacterLookup characters,
                                                     std::span<Character *const> action_targets,
                                                     std::vector<Waypoint> path,
                                                     float arrival_radius,
                                                     std::optional<glm::vec3> resume_near)
    : PatrolAiCharacterController(dialogs, std::move(characters), std::move(path), arrival_radius,
                                  resume_near),
      action_targets_(action_targets.begin(), action_targets.end())
{
}

void DemoAiCharacterController::forget_action_target(Character const &character)
{
    std::erase(action_targets_, &character);
}

CharacterIntent DemoAiCharacterController::decide_behavior(float delta_seconds)
{
    auto intent = PatrolAiCharacterController::decide_behavior(delta_seconds);
    intent.swing_weapon = std::ranges::any_of(action_targets_, [&](Character const *target) {
        return glm::distance(target->position(), character().position()) <= 3.0F;
    });
    return intent;
}
} // namespace lc1
