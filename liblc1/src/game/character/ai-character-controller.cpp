#include "lc1/game/character/ai-character-controller.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"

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
        throw Error("invalid companion order");
    goal_.reset();
    passing_side_ = 0;
    order_ = order;
}

void AiCharacterController::draw_bow(glm::vec3 aim, float lob_fraction, glm::vec2 retreat)
{
    auto &intent = combat_intent_.emplace();
    intent.body_direction = glm::vec3{aim.x, 0, aim.z};
    intent.point_direction = aim;
    intent.lob_fraction = lob_fraction;
    intent.move = retreat;
    intent.face_movement = false;
    auto const draw = character().bow_draw();
    intent.swing_weapon = !draw;
    intent.release_attack = draw && *draw >= 1;
    intent.hold_attack = !intent.release_attack;
}

void AiCharacterController::engage(Character const &target, CombatResponse response,
                                   WorldCollision const &collision)
{
    auto const &actor = character();
    auto &intent = combat_intent_.emplace();
    auto offset = target.position() - actor.position();
    offset.y = 0;
    float const distance = glm::length(offset);
    auto const direction = distance > 0 ? offset / distance : actor.body_heading();
    auto const *weapon = actor.main_hand();
    bool const non_melee = weapon && weapon->definition().action() != WeaponAction::MeleeAttack;
    bool const flee =
        response == CombatResponse::Flee || (non_melee && response == CombatResponse::Fight);
    auto heading = flee ? -direction : direction;
    // Leave the leader's collision body and the thrust path clear when closing in.
    if (response == CombatResponse::Support && actor.party() && actor.party()->leader()) {
        auto const &leader = characters_(*actor.party()->leader());
        auto const relative = leader.position() - actor.position();
        auto const ahead = glm::dot(relative, direction);
        auto const side = glm::vec3{-direction.z, 0, direction.x};
        auto const across = glm::dot(relative, side);
        auto const clearance = leader.half_width() + actor.half_width();
        if (!leader.dead() && ahead > 0 && ahead < distance && std::abs(across) < clearance) {
            auto const step = side * (across > 0 ? -clearance : clearance);
            heading = glm::normalize(direction * std::max(0.F, ahead - clearance) + step);
        }
    }
    // Test both legs of a local detour before moving around a low obstacle.
    auto const center = actor.position() + glm::vec3{0, actor.height() * 0.5F, 0};
    auto const goal = center + heading * (flee ? 3.F : distance);
    auto const width = actor.half_width();
    bool const blocked = collision.segment_blocked(center, goal, width);
    if (blocked) {
        auto const lateral = glm::vec3{-heading.z, 0, heading.x};
        for (float step = 1; step <= 6; step += 1) {
            bool found = false;
            for (float side : {1.F, -1.F}) {
                auto const waypoint =
                    center + lateral * (step * side) + heading * std::min(0.5F, distance * 0.5F);
                if (collision.segment_blocked(center, waypoint, width) ||
                    collision.segment_blocked(waypoint, goal, width))
                    continue;
                heading = glm::normalize(waypoint - center);
                found = true;
                break;
            }
            if (found)
                break;
        }
    }
    intent.body_direction = heading;
    intent.look = glm::vec2{};
    float const reach =
        weapon && !non_melee ? weapon->definition().property().range : actor.unarmed_reach();
    if (blocked || flee || heading != direction || distance > reach * 0.85F + target.half_width()) {
        intent.move = {heading.x, heading.z};
        intent.gait = Gait::Sprint;
    }
    else if (glm::dot(direction, actor.body_heading()) > 0.95F) {
        intent.swing_weapon = true;
        intent.unarmed = non_melee;
        intent.attack_direction = AttackDirection::Thrust;
    }
}

CharacterIntent AiCharacterController::decide(float delta_seconds)
{
    if (combat_intent_)
        return *combat_intent_;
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

void AiCharacterController::steer_follow(CharacterIntent &intent, WorldCollision const &collision)
{
    if (engaged())
        return;
    auto const &actor = character();
    auto const start = actor.position();
    auto const body = actor.collision_body();
    auto const forward = glm::normalize(intent.move);
    auto const lateral = glm::vec2{-forward.y, forward.x};
    // Close ranks must not treat the next marching soldier as a stationary obstacle.
    auto const lookahead =
        std::min(follow_gap_, goal_ ? body.half_width * 1.5F : std::max(1.2F, body.half_width * 4));
    auto clear = [&](glm::vec2 direction) {
        auto const step = direction * lookahead;
        auto const end = collision.move(start, step, body.half_width, body.height);
        return glm::distance(glm::vec2{end.x - start.x, end.z - start.z}, step) < .005F;
    };
    if (clear(forward)) {
        passing_side_ = 0;
        return;
    }
    // Prefer the previous passing side until the direct line clears.
    float const first = passing_side_ != 0 ? passing_side_ : 1.F;
    for (float side : {first, -first}) {
        for (glm::vec2 turn :
             {glm::vec2{.8660254F, .5F}, glm::vec2{.5F, .8660254F}, glm::vec2{0, 1}}) {
            auto const direction = forward * turn.x + lateral * (side * turn.y);
            if (!clear(direction))
                continue;
            passing_side_ = side;
            intent.move = direction * glm::length(intent.move);
            intent.body_direction = glm::vec3{direction.x, 0, direction.y};
            return;
        }
    }
}

CharacterIntent AiCharacterController::companion_update(float delta_seconds,
                                                        Character const &character)
{
    CharacterIntent intent;
    auto const *party = character.party();
    auto const id = party ? party->leader() : std::nullopt;
    auto const *leader = id ? &characters_(*id) : nullptr;
    if (!leader || !party->can_command(*leader, character))
        return intent;

    auto direction = leader->position() - character.position();
    direction.y = 0.0F;
    float stop_distance = std::max(character.companion_stop_distance(),
                                   character.half_width() + leader->half_width());
    if (goal_) {
        auto const &slot = goal_->slot;
        direction = glm::vec3{slot.position.x - character.position().x, 0,
                              slot.position.y - character.position().z};
        stop_distance = goal_->stop_distance();
        intent.body_direction = glm::vec3{slot.facing.x, 0, slot.facing.y};
        intent.crouch = goal_->kneel && glm::length(direction) < stop_distance + .1F;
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

    follow_gap_ = distance - stop_distance;
    // Separate the run and walk thresholds to avoid changing gait every tick.
    if ((!goal_ || !goal_->march) && follow_gap_ > (character.running() ? 1.F : 3.F))
        intent.gait = Gait::Run;
    float const speed = intent.gait == Gait::Run ? character.run_speed() : character.walk_speed();
    float const scale = std::min(1.F, follow_gap_ / speed / delta_seconds);
    intent.move = glm::vec2{heading.x, heading.z} * scale;
    intent.face_movement = true;
    return intent;
}

} // namespace lc1
