#include "lc1/game/character/scripted-ai-character-controller.hpp"
#include "lc1/error.hpp"

#include <utility>

namespace lc1 {
ScriptedAiCharacterController::ScriptedAiCharacterController(DialogSystem const &dialogs,
                                                             CharacterLookup characters)
    : AiCharacterController(dialogs, std::move(characters))
{
    fail("ScriptedAiCharacterController: Unimplemented");
}

CharacterIntent ScriptedAiCharacterController::decide_behavior(float)
{
    fail("ScriptedAiCharacterController: Unimplemented");
}
} // namespace lc1
