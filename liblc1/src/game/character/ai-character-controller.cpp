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
                                   WorldCollision const &collision, Gait pursuit,
                                   MeleeContext context)
{
    auto const &actor = character();
    auto &intent = combat_intent_.emplace();
    auto offset = target.position() - actor.position();
    offset.y = 0;
    float const distance = glm::length(offset);
    auto const direction = distance > 0 ? offset / distance : actor.body_heading();
    auto const *weapon = actor.main_hand();
    bool const non_melee = weapon && weapon->definition().action() != WeaponAction::MeleeAttack;
    bool const flee = response == CombatResponse::Flee;
    auto const reach = [](Character const &fighter) {
        auto const *held = fighter.main_hand();
        return held && held->definition().action() == WeaponAction::MeleeAttack
                   ? held->definition().property().range
                   : fighter.unarmed_reach();
    };
    float const range = reach(actor);
    float const gap = distance - (range * .85F + target.half_width());
    auto const center = actor.position() + glm::vec3{0, actor.height() * .5F, 0};
    auto const width = actor.half_width();
    intent.body_direction = direction;
    intent.look = glm::vec2{};
    if (!flee && actor.attack_progress() < 1) {
        // Keep the committed swing and stationary thrust path until recovery.
        intent.swing_weapon = true;
        intent.attack_direction = actor.attack_direction();
        intent.unarmed = non_melee;
        return;
    }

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
    if (!flee && heading == direction && (gap < 2.F || distance < reach(target) + width + .5F)) {
        enum class Action { Wait, Close, Strike, Guard, Dodge, Space, Flank };
        auto action = Action::Wait;
        float best = 0;
        auto offer = [&](Action candidate, float utility) {
            if (utility > best) {
                action = candidate;
                best = utility;
            }
        };
        float const skill = std::min(1.F, context.training + .04F * actor.level().value());
        float const aggression =
            .4F * actor.courage() +
            (actor.combat_behavior() == CombatBehavior::Aggressive ? .3F : 0.F);
        float const facing = glm::dot(-direction, target.body_heading());
        float const phase = target.attack_phase();
        float const enemy_range = reach(target);
        bool const threat = phase < 1 && glm::dot(direction, actor.body_heading()) > 0 &&
                            facing > .45F && distance <= enemy_range + width + .35F;
        bool const opening = target.reacting_to_hit() || (phase >= 1 && phase < 2) ||
                             (phase >= 2 && target.attack_recovery() > 0) || facing < 0;
        bool const ready = actor.attack_recovery() <= 0;
        bool const covered = target.blocks_with_shield(actor.position());
        bool const crowded = context.attackers && glm::dot(direction, context.approach) > -.15F;
        bool const mobile = !context.hold_position;
        bool const spear = weapon && weapon->definition().keyid() == game::spear.keyid;
        if (gap > 0 && mobile)
            offer(Action::Close, 1.F + std::min(gap, 1.F));
        // Character resolves the exact cooldown boundary. Queue a strike at low priority
        // while recovering so footwork and defense can still win.
        if (gap <= 0)
            offer(Action::Strike,
                  ready ? 2.F + aggression + (opening ? 1.F + skill : 0.F) - (covered ? 1.F : 0.F)
                        : .1F);
        if (threat) {
            if (actor.equipment().contains(EquipmentType::Shield))
                offer(Action::Guard, 4.F + skill);
            else if (mobile)
                offer(Action::Dodge, 2.55F + skill + (1.F - actor.morale()));
        }
        if (mobile && !ready && gap < 0 && range > enemy_range &&
            distance < enemy_range + width + .1F)
            offer(Action::Space, 1.6F + skill);
        // A lone fighter must eventually commit even if the shield keeps turning.
        if (mobile && !spear && (crowded || (covered && (!ready || gap > 0))) && !opening &&
            !threat)
            offer(Action::Flank, (crowded ? 2.8F : 1.5F) + skill - .5F * std::max(0.F, gap));

        auto const right = glm::vec3{-direction.z, 0, direction.x};
        if (action == Action::Dodge || action == Action::Space || action == Action::Flank) {
            // Alternate successive attackers around the first approach. Keep facing the threat.
            float sign =
                (context.attackers ? context.attackers : actor.id().value) % 2 ? 1.F : -1.F;
            if (crowded && std::abs(glm::dot(right, context.approach)) > .1F)
                sign = glm::dot(right, context.approach) > 0 ? 1.F : -1.F;
            bool const sweep = target.attack_direction() == AttackDirection::Left ||
                               target.attack_direction() == AttackDirection::Right;
            float advance = gap > 0 ? std::clamp(gap, .5F, 1.F) : std::max(gap, -.3F);
            float lateral = 1.F;
            if (action == Action::Space) {
                advance = -1.F;
                lateral = 0.F;
            }
            else if (action == Action::Dodge) {
                advance = sweep ? -1.F : -.25F;
                lateral = sweep ? .25F : 1.F;
            }
            for (float side : {sign, -sign}) {
                auto const step = glm::normalize(direction * advance + right * (side * lateral));
                if (!collision.segment_blocked(center, center + step * .8F, width)) {
                    intent.move = {step.x, step.z};
                    intent.gait = Gait::Run;
                    if (action == Action::Space)
                        intent.remaining_distance = -gap;
                    return;
                }
                if (lateral == 0)
                    break;
            }
            action = gap > 0 ? Action::Close : ready ? Action::Strike : Action::Wait;
        }
        if (action == Action::Wait || action == Action::Guard)
            return;
        if (action == Action::Strike) {
            if (glm::dot(direction, actor.body_heading()) <= .95F)
                return;
            if (!collision.segment_blocked(center, center + offset, width)) {
                intent.swing_weapon = true;
                intent.unarmed = non_melee;
                intent.attack_direction = AttackDirection::Thrust;
                if (!spear && !context.nearby_ally && !context.attackers &&
                    !context.hold_position) {
                    float const crossing = glm::dot(target.velocity(), right);
                    if (std::abs(crossing) > .5F)
                        intent.attack_direction =
                            crossing > 0 ? AttackDirection::Left : AttackDirection::Right;
                    else if (opening && facing > 0 && distance < range)
                        intent.attack_direction = AttackDirection::Overhead;
                }
                return;
            }
        }
    }
    // Test both legs of a local detour before moving around a low obstacle.
    auto const goal = center + heading * (flee ? 3.F : distance);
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
    intent.move = {heading.x, heading.z};
    intent.gait = flee ? Gait::Run : pursuit;
    if (!flee && !blocked && heading == direction)
        intent.remaining_distance = gap;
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
    if (*order_ == CompanionOrder::Follow || *order_ == CompanionOrder::Wait)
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
    // Use input even at contact, where the resolved velocity can already be zero.
    if (!leader->ai_controller() && !leader->debug_flying() &&
        leader->requested_move() != glm::vec2{} &&
        character.position().y < leader->position().y + leader->height() &&
        leader->position().y < character.position().y + character.height()) {
        auto const forward = glm::normalize(leader->requested_move());
        glm::vec2 const side{-forward.y, forward.x};
        glm::vec2 const offset{-direction.x, -direction.z};
        float const ahead = glm::dot(offset, forward);
        float const lateral = glm::dot(offset, side);
        float const clearance = character.half_width() + leader->half_width() + .15F;
        // Keep the lane open until the leader's body has passed the slot.
        if (ahead > -clearance && ahead < clearance + leader->walk_speed() * .8F &&
            std::abs(lateral) < clearance + .2F) {
            follow_gap_ = std::max(0.F, clearance - std::abs(lateral));
            if (ahead >= 0 && follow_gap_ > 0) {
                intent.move = lateral < 0 ? -side : side;
                intent.remaining_distance = follow_gap_;
            }
            return intent;
        }
    }
    if (*order_ == CompanionOrder::Wait)
        return intent;

    float stop_distance = std::max(character.companion_stop_distance(),
                                   character.half_width() + leader->half_width());
    if (unformed_step_) {
        direction = {unformed_step_->x, 0, unformed_step_->y};
        // Neighbours correct their spacing simultaneously. Once at rest, wait
        // for a meaningful correction before starting another stride.
        if (glm::length(direction) <= (character.moving() ? .1F : .25F))
            return intent;
        stop_distance = .05F;
    }
    else if (goal_) {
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
    intent.remaining_distance = follow_gap_;
    // Separate the run and walk thresholds to avoid changing gait every tick.
    if (follow_gap_ > (character.running() ? 1.F : 3.F))
        intent.gait = goal_ ? goal_->gait : Gait::Run;
    float const speed = intent.gait == Gait::Sprint ? character.sprint_speed()
                        : intent.gait == Gait::Run  ? character.run_speed()
                                                    : character.walk_speed();
    float const scale = std::min(1.F, follow_gap_ / speed / delta_seconds);
    intent.move = glm::vec2{heading.x, heading.z} * scale;
    intent.face_movement = true;
    return intent;
}

} // namespace lc1
