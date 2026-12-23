#pragma once
#include "lc1/game/character/ai-character-controller.hpp"

namespace lc1 {
// Idle guards return to their raid zone after a pursuit.
class IdleAiCharacterController final : public AiCharacterController {
  public:
    using AiCharacterController::AiCharacterController;

  private:
    bool waiting_for_event() const override { return true; }

    bool allows_coarse_update() const override
    {
        return autonomous() && !engaged() && !in_formation();
    }

    CharacterIntent decide_behavior(float delta_seconds) override;
};
} // namespace lc1
