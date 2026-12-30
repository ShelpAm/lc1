#include "lc1/game/ai/melee.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include <algorithm>
#include <cmath>

namespace lc1::ai {
Gait charge_gait(Character const &actor, float distance)
{
    // Leave part of a full sprint for acceleration and manoeuvring at contact.
    return distance <= .75F * actor.sprint_range() ? Gait::Sprint : Gait::Run;
}

CharacterIntent melee(Character const &actor, Character const &target, Weapon const *weapon,
                      WorldCollision const &collision, CombatResponse response,
                      MeleeContext context, Character const *leader)
{
    CharacterIntent intent;
    auto offset = target.position() - actor.position();
    offset.y = 0;
    float const distance = glm::length(offset);
    auto const direction = distance > 0 ? offset / distance : actor.body_heading();
    bool const non_melee = weapon && weapon->definition().action() != WeaponAction::MeleeAttack;
    bool const flee = response == CombatResponse::Flee;
    intent.body_direction = direction;
    intent.look = glm::vec2{};
    if (!flee && actor.melee().active()) {
        // Keep the committed swing and stationary thrust path until recovery.
        intent.swing_weapon = true;
        intent.attack_direction = actor.melee().direction();
        intent.unarmed = non_melee;
        return intent;
    }

    float const range =
        weapon && !non_melee ? weapon->definition().property().range : actor.unarmed_reach();
    float const gap = distance - (range * .85F + target.half_width());
    auto const center = actor.position() + glm::vec3{0, actor.height() * .5F, 0};
    auto const width = actor.half_width();

    // Free archers get here when there is no clear shot. Open a lane before closing in.
    if (!flee && !context.hold_position && weapon &&
        weapon->definition().kind() == WeaponKind::Ranged && actor.ammunition() &&
        distance > AiCharacterController::sidearm_distance &&
        distance < weapon->definition().property().range) {
        auto const side =
            glm::vec3{-direction.z, 0, direction.x} * (actor.id().value % 2 ? 1.F : -1.F);
        for (auto step : {side, -side}) {
            if (!collision.segment_blocked(center, center + step, width)) {
                intent.move = {step.x, step.z};
                intent.gait = Gait::Run;
                return intent;
            }
        }
        return intent;
    }
    auto heading = flee ? -direction : direction;
    // Leave the leader's collision body and the thrust path clear when closing in.
    if (response == CombatResponse::Support && leader) {
        auto const relative = leader->position() - actor.position();
        auto const ahead = glm::dot(relative, direction);
        auto const side = glm::vec3{-direction.z, 0, direction.x};
        auto const across = glm::dot(relative, side);
        auto const clearance = leader->half_width() + actor.half_width();
        if (!leader->dead() && ahead > 0 && ahead < distance && std::abs(across) < clearance) {
            auto const step = side * (across > 0 ? -clearance : clearance);
            heading = glm::normalize(direction * std::max(0.F, ahead - clearance) + step);
        }
    }
    auto const *held = target.loadout().main_hand();
    float const enemy_range = target.melee().active() ? target.melee().property().range
                              : held && held->definition().action() == WeaponAction::MeleeAttack
                                  ? held->definition().property().range
                                  : target.unarmed_reach();
    if (!flee && heading == direction && (gap < 2.F || distance < enemy_range + width + .5F)) {
        enum class Action { Wait, Close, Strike, Guard, Dodge, Space, Flank };
        auto action = Action::Wait;
        float best = 0;
        auto offer = [&](Action candidate, float utility) {
            if (utility > best) {
                action = candidate;
                best = utility;
            }
        };
        float const skill = std::min(1.F, context.training + .2F * actor.level().value());
        float const aggression =
            .4F * actor.morale().courage() +
            (actor.combat_behavior() == CombatBehavior::Aggressive ? .3F : 0.F);
        float const facing = glm::dot(-direction, target.body_heading());
        float const phase = target.melee().phase();
        bool const threat = phase < 1 && glm::dot(direction, actor.body_heading()) > 0 &&
                            facing > .45F && distance <= enemy_range + width + .35F;
        bool const opening = target.reacting_to_hit() || (phase >= 1 && phase < 2) ||
                             (phase >= 2 && target.attack_recovery() > 0) || facing < 0;
        bool const ready = actor.attack_recovery() <= 0;
        bool const crowded = context.attackers && glm::dot(direction, context.approach) > -.15F;
        bool const mobile = !context.hold_position;
        bool const spear = weapon && weapon->definition().keyid() == game::spear.keyid;
        auto const right = glm::vec3{-direction.z, 0, direction.x};
        auto strike = AttackDirection::Thrust;
        if (!spear && !context.nearby_ally && !context.attackers && mobile) {
            float const crossing = glm::dot(target.velocity(), right);
            if (std::abs(crossing) > .5F)
                strike = crossing > 0 ? AttackDirection::Left : AttackDirection::Right;
            else if (opening && facing > 0 && distance < range)
                strike = AttackDirection::Overhead;
        }
        bool const covered = target.blocks_melee(actor.position(), strike);
        bool const shield = actor.loadout().slots().contains(EquipmentType::Shield);
        bool const guard = shield || !weapon || can_guard(weapon->definition().action());
        bool const sweep = target.melee().direction() == AttackDirection::Left ||
                           target.melee().direction() == AttackDirection::Right;
        if (gap > 0 && mobile)
            offer(Action::Close, 1.F + std::min(gap, 1.F));
        // Character resolves the exact cooldown boundary. Queue a strike at low priority
        // while recovering so footwork and defense can still win.
        if (gap <= 0) {
            // Inexperienced fighters are more likely to race an incoming windup.
            float const rush =
                threat && (phase < 0 || target.melee().preparing()) ? .3F * (1 - skill) : 0;
            offer(Action::Strike, ready ? 2.F + aggression + rush + (opening ? 1.F + skill : 0.F) -
                                              (covered ? 1.F : 0.F)
                                        : .1F);
        }
        if (threat) {
            if (guard)
                offer(Action::Guard, 2.1F + skill + (shield ? 1.5F : 0.F));
            // Stepping off the line is especially valuable against a longer weapon.
            if (mobile) {
                float const reach_disadvantage = std::clamp(enemy_range - range, 0.F, 1.F);
                offer(Action::Dodge, 1.8F + 1.5F * skill + reach_disadvantage +
                                         (1.F - actor.morale().value()) - (sweep ? .5F : 0.F));
            }
        }
        if (mobile && !ready && gap < 0 && range > enemy_range &&
            distance < enemy_range + width + .1F)
            offer(Action::Space, 1.6F + skill);
        // A lone fighter must eventually commit even if the shield keeps turning.
        if (mobile && !spear && (crowded || (covered && (!ready || gap > 0))) && !opening &&
            !threat)
            offer(Action::Flank, (crowded ? 2.8F : 1.5F) + skill - .5F * std::max(0.F, gap));

        if (action == Action::Dodge || action == Action::Space || action == Action::Flank) {
            // Alternate successive attackers around the first approach. Keep facing the threat.
            float sign =
                (context.attackers ? context.attackers : actor.id().value) % 2 ? 1.F : -1.F;
            if (crowded && std::abs(glm::dot(right, context.approach)) > .1F)
                sign = glm::dot(right, context.approach) > 0 ? 1.F : -1.F;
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
                    intent.gait = action == Action::Dodge ? Gait::Run : Gait::Walk;
                    if (action == Action::Space)
                        intent.remaining_distance = -gap;
                    return intent;
                }
                if (lateral == 0)
                    break;
            }
            action = threat && guard ? Action::Guard
                     : gap > 0       ? Action::Close
                     : ready         ? Action::Strike
                                     : Action::Wait;
        }
        if (action == Action::Guard) {
            intent.guard = combat::guard_against(target.melee().direction());
            return intent;
        }
        if (action == Action::Wait)
            return intent;
        if (action == Action::Strike) {
            if (glm::dot(direction, actor.body_heading()) <= .95F)
                return intent;
            if (!collision.segment_blocked(center, center + offset, width)) {
                intent.swing_weapon = true;
                intent.unarmed = non_melee;
                intent.attack_direction = strike;
                return intent;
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
    bool const direct = !blocked && heading == direction;
    float const receding = glm::dot(target.velocity(), direction);
    // Equal runners never cross a fixed distance threshold. Burst when it buys ground,
    // leaving a margin for measured velocity near the pursuer's own top speed.
    bool const chase = direct && target.running() && receding > target.walk_speed() &&
                       receding < actor.sprint_speed() - .25F;
    intent.gait = flee             ? Gait::Sprint
                  : context.charge ? charge_gait(actor, distance)
                  : chase          ? Gait::Sprint
                                   : Gait::Run;
    if (!flee && direct)
        intent.remaining_distance = gap;
    return intent;
}
} // namespace lc1::ai
