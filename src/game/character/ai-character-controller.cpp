#include "lc1/game/character/ai-character-controller.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/party.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {
AiCharacterController::AiCharacterController(DialogSystem const &dialogs,
                                             CharacterLookup characters)
    : dialogs_(&dialogs), characters_(std::move(characters))
{
}

void AiCharacterController::set_order(CompanionOrder order)
{
    if (order != CompanionOrder::None && order != CompanionOrder::Follow &&
        order != CompanionOrder::Wait)
        fail("invalid companion order");
    order_ = order;
}

CharacterIntent AiCharacterController::decide(float delta_seconds)
{
    auto const &character = this->character();
    if (auto const *dialog = dialogs_->find(character)) {
        CharacterIntent intent;
        intent.body_direction =
            (dialog->talker() == &character ? dialog->target() : dialog->talker())->position() -
            character.position();
        return intent;
    }
    if (!order_)
        return decide_behavior(delta_seconds);
    if (*order_ == CompanionOrder::Follow)
        return companion_update(delta_seconds, character);
    return {};
}

bool AiCharacterController::autonomous() const
{
    return !order_;
}

bool AiCharacterController::patrolling() const
{
    return false;
}

std::optional<CompanionOrder> AiCharacterController::companion_order() const
{
    return order_ == CompanionOrder::None ? std::nullopt : order_;
}

CharacterIntent AiCharacterController::companion_update(float delta_seconds,
                                                        Character const &character)
{
    CharacterIntent intent;
    auto const *party = character.config().party;
    auto const id = party ? party->leader() : std::nullopt;
    auto const *leader = id ? &characters_(*id) : nullptr;
    if (!leader || !party->can_command(*leader, character))
        return intent;

    auto direction = leader->position() - character.position();
    direction.y = 0.0F;
    float const distance = glm::length(direction);
    float const stop_distance = std::max(2.0F, character.half_width() + leader->half_width());
    if (distance <= stop_distance || character.config().walk_speed() <= 0.0F)
        return intent;

    auto const heading = direction / distance;
    // Facing the leader is a character intent, not a controller-side pose change. Keep it
    // even on a zero-time step; the movement below is limited to the remaining gap.
    intent.body_direction = heading;
    if (delta_seconds <= 0.0F)
        return intent;

    float const step_seconds =
        std::min(delta_seconds, (distance - stop_distance) / character.config().walk_speed());
    float const scale = std::clamp(step_seconds / delta_seconds, 0.0F, 1.0F);
    intent.move = glm::vec2{heading.x, heading.z} * scale;
    intent.face_movement = true;
    return intent;
}

} // namespace lc1
