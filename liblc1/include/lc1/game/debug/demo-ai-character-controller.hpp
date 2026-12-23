#pragma once
#include "lc1/game/character/patrol-ai-character-controller.hpp"

#include <span>

namespace lc1 {
// Scenario-only patrol with explicit targets for the nearby weapon-use demonstration.
class DemoAiCharacterController final : public PatrolAiCharacterController {
  public:
    bool allows_coarse_update() const override { return false; }

    DemoAiCharacterController(DialogSystem const &dialogs, CharacterLookup characters,
                              std::span<Character *const> action_targets,
                              std::vector<Waypoint> path, float arrival_radius,
                              std::optional<glm::vec3> resume_near = std::nullopt);
    void forget_action_target(Character const &character);

  private:
    CharacterIntent decide_behavior(float delta_seconds) override;
    // Read-only borrows; remove a target before its character is destroyed.
    std::vector<Character *> action_targets_;
};
} // namespace lc1
