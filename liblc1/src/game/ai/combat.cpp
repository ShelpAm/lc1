#include "lc1/game/ai/melee.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include <algorithm>
#include <limits>

namespace lc1 {
namespace {
glm::vec2 ground(Character const &actor)
{
    auto const p = actor.position();
    return {p.x, p.z};
}

} // namespace

float Candidate::utility_cost(CharacterId preferred) const
{
    float const crowd = .65F * std::min(contact->attackers.count, 3U);
    float const focus = contact->actor->id() == preferred ? .85F : 0.F;
    float const opening = contact->reacting ? .35F : 0.F;
    return distance + crowd - focus - opening;
}

bool Candidate::worse(Candidate const &a, Candidate const &b)
{
    if (a.support != b.support)
        return b.support;
    if (a.cost != b.cost)
        return a.cost > b.cost;
    return a.contact->actor->id() > b.contact->actor->id();
}

void ai::rank_targets(Character const &actor, Observation &view,
                      FormationDirective const *directive, CharacterId preferred,
                      WorldCollision const &collision)
{
    auto const *group = directive ? directive->group : nullptr;
    if (group && (directive->recall || group->routing || group->target ||
                  group->adherence.value() == FormationAdherence::Strict)) {
        view.candidates = {};
        return;
    }

    bool const defensive = actor.combat_behavior() == CombatBehavior::Defensive;
    auto candidates = view.candidates;
    std::size_t n = 0;
    for (auto candidate : candidates) {
        auto const &other = *candidate.contact->actor;
        if (group && !group->allows_pursuit(ground(other), directive->leader))
            continue;
        if (!candidate.support && !candidate.personal && defensive) {
            if (!group && candidate.distance < view.danger_distance &&
                (actor.morale().routing() || actor.morale().courage() < .35F) &&
                !collision.segment_blocked(actor.eye_position(), other.eye_position(), 0)) {
                view.hazard = &other;
                view.danger_distance = candidate.distance;
            }
            continue;
        }
        candidate.cost = candidate.utility_cost(preferred);
        candidates[n++] = candidate;
    }
    view.candidates = candidates.first(n);
    std::ranges::make_heap(view.candidates, Candidate::worse);
}

namespace {
struct Target {
    Character const *actor{};
    Attackers *attackers{};
    CombatResponse response = CombatResponse::Fight;
};

Target select_target(Character const &actor, Observation &view, CharacterId preferred,
                     WorldCollision const &collision)
{
    if (view.retaliate)
        return {view.retaliate, view.shooter ? &view.shooter->attackers : nullptr,
                CombatResponse::Support};
    auto candidates = view.candidates;
    // Reservations only increase costs within a batch. The first unchanged
    // heap minimum is therefore also the exact serial winner.
    while (!candidates.empty()) {
        auto const &best = candidates.front();
        float const cost = best.utility_cost(preferred);
        if (cost != best.cost) {
            std::ranges::pop_heap(candidates, Candidate::worse);
            candidates.back().cost = cost;
            std::ranges::push_heap(candidates, Candidate::worse);
            continue;
        }
        auto &contact = *best.contact;
        if (!collision.segment_blocked(actor.eye_position(), contact.actor->eye_position(), 0))
            return {contact.actor, &contact.attackers,
                    best.support ? CombatResponse::Support : CombatResponse::Fight};
        std::ranges::pop_heap(candidates, Candidate::worse);
        candidates = candidates.first(candidates.size() - 1);
    }
    return {};
}

bool armed(Character const &actor, Weapon const *weapon)
{
    return weapon && (weapon->definition().kind() == WeaponKind::Melee ||
                      (weapon->definition().kind() == WeaponKind::Ranged && actor.ammunition()));
}
} // namespace

AiCharacterController::CombatPlan AiCharacterController::combat(float dt,
                                                                FormationDirective const *directive)
{
    auto const &actor = character();
    auto const &collision = *context_->collision();
    auto const *group = directive ? directive->group : nullptr;
    bool const strict = group && group->adherence.value() == FormationAdherence::Strict;
    bool const charge = group && group->order == FormationOrder::Charge;
    auto view = context_->observe();
    auto chosen = select_target(actor, view, preferred_target(context_->time()), collision);
    auto const *enemy = group ? directive->enemy : chosen.actor;
    auto const distance = enemy ? glm::distance(actor.position(), enemy->position())
                                : std::numeric_limits<float>::infinity();
    CombatPlan plan;
    auto const *weapon = actor.loadout().main_hand();
    // Plan against the intended loadout. Inventory is committed only during execution.
    if (!actor.melee().active() && (!directive || !directive->recall)) {
        auto const stowed_bow = actor.loadout().stowed_bow(actor.bag());
        if (stowed_bow && distance > 6 && actor.ammunition())
            weapon = context_->weapon(stowed_bow);
        else if (!stowed_bow && actor.loadout().ranged() && distance <= 16 &&
                 (distance <= sidearm_distance || !actor.ammunition())) {
            if (auto const *backup = context_->sidearm(actor))
                weapon = backup;
        }
    }
    if (weapon != actor.loadout().main_hand())
        plan.equip = weapon->definition().keyid();
    bool const ranged = weapon && weapon->definition().kind() == WeaponKind::Ranged;
    auto const training = group ? group->training : 0.F;
    if (group || chosen.actor || view.hazard)
        plan.pressure = CombatPressure{};
    if (chosen.actor) {
        auto const &target = *chosen.actor;
        focus_ = target.id();
        focus_until_ = context_->time() + .8;
        if (context_->arrest(actor, target))
            chosen.response = CombatResponse::Arrest;
        else if (!context_->dueling(actor, target)) {
            auto const enemies = std::ranges::count(view.opposition, target.party());
            float const disadvantage = float(enemies) / float(std::max(1U, view.allies)) - 1.F;
            float const pressure =
                .55F * disadvantage +
                (armed(target, target.loadout().main_hand()) && !armed(actor, weapon) ? .55F : 0.F);
            float const resolve =
                actor.morale().courage() + .5F * (actor.morale().value() - 1.F) + .2F * training;
            plan.pressure = CombatPressure{pressure, training};
            auto morale = actor.morale();
            morale.update(dt, plan.pressure);
            if (morale.routing() || resolve < pressure)
                chosen.response = CombatResponse::Flee;
        }
    }
    else if (view.hazard)
        chosen = {view.hazard, nullptr, CombatResponse::Flee};

    bool hold = false;
    if (group) {
        plan.in_formation = !directive->neighbours;
        if (directive->recall || group->routing)
            return plan;
        if (ranged && chosen.response != CombatResponse::Flee && actor.ammunition()) {
            if (!enemy || !group->fire || (group->volley && !actor.archery().draw()))
                return plan;
            auto const &target = group->target || group->focus.value()
                                     ? *enemy
                                     : context_->nearest_enemy(actor, *directive);
            bool const defend = !group->allows_pursuit(ground(target), directive->leader);
            if (!defend || directive->error <= .5F)
                plan.action = aim_bow(target, *weapon, group->lob.value());
            hold = strict || defend;
            if (!plan.action)
                return plan;
        }
        else if (!chosen.actor) {
            if (!enemy || ranged || !group->allows_pursuit(ground(*enemy), directive->leader))
                return plan;
            float const reach = weapon && weapon->definition().kind() == WeaponKind::Melee
                                    ? weapon->definition().property().range
                                    : actor.unarmed_reach();
            if ((strict || (!charge && group->order != FormationOrder::Engage)) &&
                distance > reach * .85F + enemy->half_width())
                return plan;
            chosen = {enemy, directive->approaches, CombatResponse::Support};
            hold = strict;
        }
        plan.in_formation = hold;
    }
    else if (chosen.actor && ranged && chosen.response != CombatResponse::Flee)
        plan.action = aim_bow(*chosen.actor, *weapon, false);

    if (!plan.action && chosen.actor) {
        MeleeContext melee{.training = training,
                           .hold_position = hold,
                           .nearby_ally = view.nearby_ally || (group && group->members.size() > 1)};
        if (auto *slots = chosen.attackers; slots && chosen.response != CombatResponse::Flee) {
            melee.approach = slots->approach;
            melee.attackers = slots->count++;
            auto const offset = chosen.actor->position() - actor.position();
            if (!melee.attackers && glm::length(offset) > 0)
                slots->approach = glm::normalize(offset);
        }
        auto const leader =
            chosen.response == CombatResponse::Support ? actor.party()->leader() : std::nullopt;
        plan.action = ai::melee(actor, *chosen.actor, weapon, collision, chosen.response,
                                charge ? Gait::Sprint : Gait::Run, melee,
                                leader ? &context_->character(*leader) : nullptr);
    }
    if (hold && plan.action) {
        plan.action->move = {};
        plan.action->crouch = directive->goal.kneel;
    }
    return plan;
}
} // namespace lc1
