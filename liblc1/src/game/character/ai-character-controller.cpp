#include "lc1/game/character/ai-character-controller.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {
void AiCharacterController::set_order(CompanionOrder order)
{
    if (order != CompanionOrder::None && order != CompanionOrder::Follow &&
        order != CompanionOrder::Wait)
        throw Error("invalid companion order");
    passing_side_ = 0;
    order_ = order;
}

CharacterIntent AiCharacterController::decide(float delta_seconds)
{
    auto const &actor = character();
    if (actor.reacting_to_hit())
        return {};
    auto const *directive = context_->order(actor.id());
    auto const plan = context_->collision() ? combat(delta_seconds, directive) : CombatPlan{};
    CharacterIntent intent;
    if (plan.action)
        intent = *plan.action;
    else if (auto const *dialog = context_->dialogs->find(actor)) {
        intent.body_direction =
            (dialog->talker() == &actor ? dialog->target() : dialog->talker())->position() -
            actor.position();
    }
    else if (!order_)
        intent = decide_behavior(delta_seconds);
    else if (*order_ == CompanionOrder::Follow || *order_ == CompanionOrder::Wait) {
        intent = companion_update(delta_seconds, actor, directive);
        if (*order_ == CompanionOrder::Follow && intent.remaining_distance)
            steer_around(intent, *intent.remaining_distance, plan.in_formation);
    }
    intent.engaged = plan.action.has_value();
    intent.in_formation = plan.in_formation;
    intent.pressure = plan.pressure;
    intent.guard = intent.in_formation && directive->goal.guard &&
                   actor.loadout().slots().contains(EquipmentType::Shield);
    intent.equip_weapon = plan.equip;
    return intent;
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

void AiCharacterController::steer_around(CharacterIntent &intent, float distance, bool in_formation)
{
    auto const *collision = context_->steering();
    auto const &actor = character();
    if (!collision || actor.debug_flying() || intent.move == glm::vec2{})
        return;
    auto const start = actor.position();
    auto const body = actor.collision_body();
    auto const forward = glm::normalize(intent.move);
    auto const lateral = glm::vec2{-forward.y, forward.x};
    // Close ranks must not treat the next marching soldier as a stationary obstacle.
    auto const lookahead = std::min(distance, in_formation ? body.half_width * 1.5F
                                                           : std::max(1.2F, body.half_width * 4));
    auto clear = [&](WorldCollision const &scene, glm::vec2 direction) {
        auto const step = direction * lookahead;
        auto const end = scene.move(start, step, body.half_width, body.height);
        return glm::distance(glm::vec2{end.x - start.x, end.z - start.z}, step) < .005F;
    };
    // Waypoints can lead up stairs. Only detour from their line when a body blocks it.
    if (clear(*collision, forward) || (autonomous() && !clear(*context_->collision(), forward))) {
        passing_side_ = 0;
        return;
    }
    // Prefer the previous passing side until the direct line clears.
    float const first = passing_side_ != 0 ? passing_side_ : 1.F;
    for (float side : {first, -first}) {
        for (glm::vec2 turn :
             {glm::vec2{.8660254F, .5F}, glm::vec2{.5F, .8660254F}, glm::vec2{0, 1}}) {
            auto const direction = forward * turn.x + lateral * (side * turn.y);
            if (!clear(*collision, direction))
                continue;
            passing_side_ = side;
            intent.move = direction * glm::length(intent.move);
            intent.body_direction = glm::vec3{direction.x, 0, direction.y};
            return;
        }
    }
}

CharacterIntent AiCharacterController::companion_update(float delta_seconds,
                                                        Character const &character,
                                                        FormationDirective const *directive)
{
    CharacterIntent intent;
    auto const *party = character.party();
    auto const id = party ? party->leader() : std::nullopt;
    auto const *leader = id ? &context_->character(*id) : nullptr;
    if (!leader || !party->can_command(*leader, character))
        return intent;

    auto const *goal = directive && !directive->neighbours ? &directive->goal : nullptr;
    auto direction = leader->position() - character.position();
    direction.y = 0.0F;
    auto const move = context_->player_move(leader->id());
    // Use input even at contact, where the resolved velocity can already be zero.
    if (!leader->ai_controller() && !leader->debug_flying() && move != glm::vec2{} &&
        character.position().y < leader->position().y + leader->height() &&
        leader->position().y < character.position().y + character.height()) {
        auto const forward = glm::normalize(move);
        glm::vec2 const side{-forward.y, forward.x};
        glm::vec2 const offset{-direction.x, -direction.z};
        float const ahead = glm::dot(offset, forward);
        float const lateral = glm::dot(offset, side);
        float const clearance = character.half_width() + leader->half_width() + .15F;
        // Keep the lane open until the leader's body has passed the slot.
        if (ahead > -clearance && ahead < clearance + leader->walk_speed() * .8F &&
            std::abs(lateral) < clearance + .2F) {
            float const gap = std::max(0.F, clearance - std::abs(lateral));
            if (ahead >= 0 && gap > 0) {
                intent.move = lateral < 0 ? -side : side;
                intent.remaining_distance = gap;
            }
            return intent;
        }
    }
    if (*order_ == CompanionOrder::Wait)
        return intent;

    float stop_distance = std::max(character.companion_stop_distance(),
                                   character.half_width() + leader->half_width());
    if (directive && directive->neighbours) {
        auto const &[nearest, separation] = *directive->neighbours;
        float const spacing = character.companion_stop_distance();
        float const slack = std::clamp(2.F * spacing - nearest, 0.F, spacing);
        float const radius =
            std::max(1.75F * spacing + slack, character.half_width() + leader->half_width());
        // Bound the correction so even the last soldier in a crowd catches up.
        auto step = separation / std::max(1.F, glm::length(separation));
        auto const distance = glm::length(direction);
        if (distance > radius)
            step += glm::vec2{direction.x, direction.z} * ((distance - radius) / distance);
        direction = {step.x, 0, step.y};
        // Neighbours correct their spacing simultaneously. Once at rest, wait
        // for a meaningful correction before starting another stride.
        if (glm::length(direction) <= (character.moving() ? .1F : .25F))
            return intent;
        stop_distance = .05F;
    }
    else if (goal) {
        auto const &slot = goal->slot;
        direction = glm::vec3{slot.position.x - character.position().x, 0,
                              slot.position.y - character.position().z};
        stop_distance = goal->stop_distance();
        intent.body_direction = glm::vec3{slot.facing.x, 0, slot.facing.y};
        auto const &group = *directive->group;
        if (directive->enemy && !directive->recall && character.loadout().ranged() && group.fire &&
            !group.routing && group.order != FormationOrder::Retreat) {
            auto offset = directive->enemy->position() - character.position();
            offset.y = 0;
            if (glm::length(offset) > .01F)
                intent.body_direction = glm::normalize(offset);
        }
        intent.crouch = goal->kneel && glm::length(direction) < stop_distance + .1F;
    }
    float const distance = glm::length(direction);
    if (distance <= stop_distance || character.walk_speed() <= 0.0F)
        return intent;

    auto const heading = direction / distance;
    // Facing the leader is a character intent; Character advances the turn with elapsed time.
    // The movement below is limited to the remaining gap.
    intent.body_direction = heading;
    if (delta_seconds <= 0.0F)
        return intent;

    float const gap = distance - stop_distance;
    intent.remaining_distance = gap;
    // Separate the run and walk thresholds to avoid changing gait every tick.
    if (gap > (character.running() ? 1.F : 3.F))
        intent.gait = goal ? goal->gait : Gait::Run;
    float const speed = intent.gait == Gait::Sprint ? character.sprint_speed()
                        : intent.gait == Gait::Run  ? character.run_speed()
                                                    : character.walk_speed();
    float const scale = std::min(1.F, gap / speed / delta_seconds);
    intent.move = glm::vec2{heading.x, heading.z} * scale;
    intent.face_movement = true;
    return intent;
}

} // namespace lc1
