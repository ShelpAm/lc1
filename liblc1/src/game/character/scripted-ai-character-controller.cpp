#include "lc1/game/character/scripted-ai-character-controller.hpp"
#include "lc1/error.hpp"

#include <utility>

namespace lc1 {
ScriptedAiCharacterController::ScriptedAiCharacterController(AiContext const &context)
    : AiCharacterController(context)
{
    throw Error("ScriptedAiCharacterController: Unimplemented");
}

CharacterIntent ScriptedAiCharacterController::decide_behavior(float)
{
    throw Error("ScriptedAiCharacterController: Unimplemented");
}
} // namespace lc1
