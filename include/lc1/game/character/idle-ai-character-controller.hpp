#pragma once
#include "lc1/game/character/ai-character-controller.hpp"

namespace lc1 {
// Stays idle until a dialog or party order requires a response.
class IdleAiCharacterController final : public AiCharacterController {
  public:
    using AiCharacterController::AiCharacterController;

  private:
    CharacterIntent decide_behavior(float delta_seconds) override;
};
} // namespace lc1
