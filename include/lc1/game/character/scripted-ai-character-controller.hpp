#pragma once
#include "lc1/game/character/ai-character-controller.hpp"

namespace lc1 {
// Unimplemented: construction fails until a script runtime and its contract are defined.
class ScriptedAiCharacterController final : public AiCharacterController {
  public:
    ScriptedAiCharacterController(DialogSystem const &dialogs, CharacterLookup characters);

  private:
    CharacterIntent decide_behavior(float delta_seconds) override;
};
} // namespace lc1
