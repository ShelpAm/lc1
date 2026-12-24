#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <utility>

namespace lc1 {
namespace {
bool pair_matches(std::uint32_t a, std::uint32_t b, std::uint32_t x, std::uint32_t y)
{
    return (a == x && b == y) || (a == y && b == x);
}
} // namespace

FactionRelation Relations::relation(std::uint32_t a, std::uint32_t b) const
{
    for (auto r : diplomacy)
        if (pair_matches(r.first, r.second, a, b))
            return r;
    return {a, b};
}

bool Relations::detained(std::uint32_t id) const
{
    return std::ranges::any_of(crimes, [&](auto c) { return c.offender == id && c.sentence > 0; });
}

bool Relations::wanted(std::uint32_t offender, std::uint32_t faction) const
{
    return std::ranges::any_of(crimes, [&](auto c) {
        return c.offender == offender && c.faction == faction && c.fine > 0;
    });
}

bool Relations::dueling(std::uint32_t a, std::uint32_t b) const
{
    return std::ranges::any_of(duels,
                               [&](auto d) { return pair_matches(d.first, d.second, a, b); });
}

bool Relations::resents(std::uint32_t holder, std::uint32_t target) const
{
    return std::ranges::any_of(grudges,
                               [&](auto g) { return g.holder == holder && g.target == target; });
}

void GameWorld::change_relation(FactionRelation relation)
{
    auto &[a, b, opinion, status] = relation;
    opinion = std::clamp(opinion, -100, 100);
    auto &records = relations_.diplomacy;
    auto it = std::ranges::find_if(records,
                                   [&](auto r) { return pair_matches(a, b, r.first, r.second); });
    if (it == records.end())
        records.push_back(relation);
    else
        *it = relation;
}

bool GameWorld::enforces(Character const &actor, Character const &other) const
{
    return std::ranges::contains(relations_.guards, actor.id().value) &&
           relations_.wanted(other.id().value, actor.party()->faction());
}

bool GameWorld::raiding(Character const &actor, Character const &other) const
{
    auto const a = actor.party()->faction(), b = other.party()->faction();
    auto const &zone = actor.party()->raid_zone();
    bool const ambush = zone && zone->contains(actor.position()) &&
                        zone->contains(other.position()) && !other.debug_flying();
    if (a == b || (!ambush && !std::ranges::any_of(relations_.raids, [&](auto r) {
            return r.raider == actor.id().value && r.faction == b;
        })))
        return false;
    auto const status = relations_.relation(a, b).status;
    return status != DiplomaticStatus::Alliance && status != DiplomaticStatus::Truce;
}

bool GameWorld::threatens_member(Party const &party, Character const &target) const
{
    return std::ranges::any_of(member_threats_, [&](auto const &entry) {
        return entry.first.second == target.id().value &&
               character(CharacterId{entry.first.first}).party() == &party;
    });
}

bool GameWorld::is_hostile(Character const &observer, Character const &target) const
{
    auto const *a = observer.party(), *b = target.party();
    auto const x = observer.id().value, y = target.id().value;
    if (x == y || a->has_captive(observer.id()) || b->has_captive(target.id()))
        return false;
    if (relations_.dueling(x, y) || relations_.resents(x, y) || enforces(observer, target))
        return true;
    if (a == b)
        return false;
    if (threatens_member(*a, target))
        return true;
    if (conflicts_.contains(std::minmax(a->keyid(), b->keyid())) || raiding(observer, target) ||
        (b->raid_zone() && raiding(target, observer)))
        return true;
    return relations_.at_war(a->faction(), b->faction());
}

bool Relations::at_war(std::uint32_t a, std::uint32_t b) const
{
    auto const status = relation(a, b).status;
    if (status != DiplomaticStatus::Peace)
        return status == DiplomaticStatus::War;
    // A direct ally joins a war, but its own allies do not inherit that obligation.
    for (auto pact : diplomacy) {
        if (pact.status != DiplomaticStatus::Alliance)
            continue;
        for (auto [member, opponent] : {std::pair{a, b}, std::pair{b, a}}) {
            if (member != pact.first && member != pact.second)
                continue;
            auto const ally = member == pact.first ? pact.second : pact.first;
            if (relation(ally, opponent).status == DiplomaticStatus::War)
                return true;
        }
    }
    return false;
}

ActionResult GameWorld::apply_social(Character &actor, SocialRequest request)
{
    using enum SocialAction;
    if (request.action >= Loot)
        return apply_campaign(actor, request);
    if (!actor.can_act() || relations_.detained(actor.id().value) ||
        actor.party()->has_captive(actor.id()))
        return ActionResult::Unavailable;
    auto const x = actor.id().value, f = actor.party()->faction(), y = request.target;
    auto const action = request.action;
    auto &state = relations_;
    if (action == PayFine) {
        for (auto &crime : state.crimes)
            if (crime.offender == x && crime.faction == y && crime.fine) {
                if (!actor.bag().remove(game::moneta, crime.fine))
                    return ActionResult::Funds;
                crime.fine = 0;
                return ActionResult::Done;
            }
        return ActionResult::Unavailable;
    }
    if (action == Yield) {
        std::erase_if(state.duels, [&](auto d) { return d.first == x || d.second == x; });
        return ActionResult::Done;
    }
    if (action == Duel || action == Trade || action == Grudge || action == Forgive) {
        auto it = characters_.find(y);
        if (it == characters_.end() || x == y)
            return ActionResult::Target;
        auto &other = *it->second;
        if (action == Forgive) {
            std::erase_if(state.grudges, [&](auto g) { return g.holder == x && g.target == y; });
            return ActionResult::Done;
        }
        if (!other.can_act() || other.party()->has_captive(other.id()))
            return ActionResult::Target;
        if (action == Grudge) {
            if (!state.resents(x, y))
                state.grudges.push_back({x, y});
            return ActionResult::Done;
        }
        auto const g = other.party()->faction();
        if (is_hostile(actor, other) || is_hostile(other, actor))
            return ActionResult::Hostile;
        if (!other.ai_controller() || glm::distance(actor.position(), other.position()) > 4 ||
            WorldCollision{continent_, trees_, ore_nodes_, &terrain_}.segment_blocked(
                actor.eye_position(), other.eye_position(), 0))
            return ActionResult::Distance;
        if (action == Duel) {
            if (std::ranges::any_of(state.duels, [&](auto d) {
                    return d.first == x || d.second == x || d.first == y || d.second == y;
                }))
                return ActionResult::Busy;
            state.duels.push_back({x, y});
        }
        else {
            auto relation = state.relation(f, g);
            if (relation.opinion <= -50 || state.wanted(x, g))
                return ActionResult::Embargo;
            if (southfield_ && y == southfield_->merchant && !southfield_->market_open())
                return ActionResult::Unavailable;
            auto buyer = actor.bag(), seller = other.bag();
            if (!buyer.remove(game::moneta, 1))
                return ActionResult::Funds;
            if (!seller.remove(game::wood, 1))
                return ActionResult::Stock;
            if (!buyer.add(game::wood, 1) || !seller.add(game::moneta, 1))
                return ActionResult::Capacity;
            actor.bag() = std::move(buyer);
            other.bag() = std::move(seller);
            if (f != g) {
                ++relation.opinion;
                change_relation(relation);
            }
        }
        return ActionResult::Done;
    }
    if (!factions_.contains(y) || y == f)
        return ActionResult::Target;
    if (action == Raid || action == StopRaiding) {
        std::erase_if(state.raids, [&](auto r) { return r.raider == x && r.faction == y; });
        if (action == Raid)
            state.raids.push_back({x, y});
        return ActionResult::Done;
    }
    if (actor.party()->leader() != actor.id())
        return ActionResult::Leader;
    auto relation = state.relation(f, y);
    switch (action) {
    case War:
        relation.status = DiplomaticStatus::War;
        break;
    case Peace:
        relation.status = DiplomaticStatus::Peace;
        break;
    case Truce:
        relation.status = DiplomaticStatus::Truce;
        break;
    case Alliance:
        relation.status = DiplomaticStatus::Alliance;
        break;
    case Improve:
        relation.opinion += 10;
        break;
    case Insult:
        relation.opinion -= 10;
        break;
    default:
        return ActionResult::Unavailable;
    }
    change_relation(relation);
    if (action == Peace || action == Truce || action == Alliance)
        std::erase_if(conflicts_, [&](auto const &entry) {
            return pair_matches(f, y, parties_.at(entry.first.first).faction(),
                                parties_.at(entry.first.second).faction());
        });
    return ActionResult::Done;
}

void GameWorld::resolve_hit(Character &attacker, Character &victim, float damage)
{
    auto const *a = attacker.party(), *b = victim.party();
    auto const x = attacker.id().value, y = victim.id().value;
    auto const f = a->faction(), g = b->faction();
    auto &state = relations_;
    for (auto &[id, player] : players_)
        if (player.character == &victim)
            player.feedback.hit_from = attacker.position() - victim.position();
    if (state.dueling(x, y)) {
        victim.take_damage(std::min(damage, std::max(0.F, victim.health().current() - 1.F)));
        std::erase_if(state.duels, [&](auto d) { return pair_matches(x, y, d.first, d.second); });
        return;
    }
    // A guard's swing or arrow can outlast the warrant.
    if (attacker.ai_controller() && std::ranges::contains(state.guards, x) &&
        (victim.incapacitated() || !is_hostile(attacker, victim)))
        return;
    if (enforces(attacker, victim)) {
        dialogs_.interrupt(victim);
        bool const down = damage >= victim.health().current();
        victim.take_damage(std::min(damage, std::max(0.F, victim.health().current() - 1.F)), false);
        if (!down && a != b)
            member_threats_[{y, x}] = 0;
        if (down) {
            auto &warrant = *std::ranges::find_if(state.crimes, [&](auto const &entry) {
                return entry.offender == y && entry.faction == f;
            });
            if (!victim.bag().remove(game::moneta, warrant.fine)) {
                warrant.sentence = warrant.detention_duration();
                victim.set_detained(true);
            }
            warrant.fine = 0;
            conflicts_.erase(std::minmax(a->keyid(), b->keyid()));
        }
        return;
    }
    if (victim.wounded())
        return;
    if (campaign_)
        campaign_hit(attacker, victim, damage);
    victim.take_damage(damage);
    if (southfield_ && (victim.dead() || victim.wounded()) && a != b) {
        for (auto &r : southfield_->robberies.value())
            if (r.raider == y && !r.victor) {
                r.victor = a->keyid();
                r.finisher = x;
            }
    }
    if (a->has_captive(attacker.id()) || b->has_captive(victim.id()))
        return;
    // Only surviving free members can lose morale or witness this death.
    // Reuse the victim's party instead of scanning the continent twice.
    std::vector<Character *> survivors;
    if (victim.dead()) {
        auto consider = [&](CharacterId id) {
            auto &member = character(id);
            if (!member.dead())
                survivors.push_back(&member);
        };
        if (auto leader = b->leader())
            consider(*leader);
        for (auto id : b->members())
            consider(id);
        for (auto *member : survivors) {
            if (b->leader() == victim.id())
                member->adjust_morale(-.3F);
            else if (glm::distance(member->position(), victim.position()) <= 16 &&
                     !std::ranges::any_of(b->formations(), [&](auto const &group) {
                         return std::ranges::contains(group.members, y) &&
                                std::ranges::contains(group.members, member->id().value);
                     }))
                member->adjust_morale(-.15F);
        }
    }
    bool const feud = state.resents(x, y) || state.resents(y, x);
    if (a == b && !feud)
        return;
    // Resisting a guard is still assault. The intervention does not implicate the
    // guard's party, whose other members may be uninvolved civilians.
    bool const intervention = threatens_member(*a, victim);
    bool const defense = is_hostile(victim, attacker);
    bool const raid = raiding(attacker, victim);
    bool const lawful = (defense && !(raid && a->raid_zone())) ||
                        (is_hostile(attacker, victim) && !intervention && !feud && !raid);
    // An explicit attack order is deliberate, even against a neutral character.
    bool const ordered = std::ranges::any_of(a->formations(), [&](auto const &group) {
        return group.target == y && std::ranges::contains(group.members, x);
    });
    if (!ordered && !lawful && !raid && !victim.dead() && !feud &&
        ((attacker.ai_controller() && !intervention) ||
         state.relation(f, g).status == DiplomaticStatus::Alliance ||
         std::ranges::any_of(conflicts_, [&](auto const &entry) {
             return entry.first.first == a->keyid() || entry.first.second == a->keyid();
         }))) {
        if (warnings_.try_emplace({x, y}, 5).second)
            return;
        warnings_.erase({x, y});
    }
    if (feud) {
        if (a != b)
            member_threats_[{y, x}] = 0;
        if (!victim.dead() && !state.resents(y, x))
            state.grudges.push_back({y, x});
    }
    else if (!intervention && std::ranges::contains(state.guards, y) &&
             (!lawful || enforces(victim, attacker)))
        member_threats_[{y, x}] = 0;
    else if (!intervention) {
        auto &conflict = conflicts_[std::minmax(a->keyid(), b->keyid())];
        conflict.lost_contact = 0;
    }
    if (raid && victim.bag().quantity_of(game::moneta.keyid) &&
        attacker.bag().add(game::moneta, 1)) {
        victim.bag().remove(game::moneta, 1);
        if (southfield_ && a->raid_zone())
            record_robbery(attacker, victim);
    }
    auto crime = std::ranges::find_if(state.crimes,
                                      [&](auto c) { return c.offender == x && c.faction == g; });
    if (lawful && !(victim.dead() && crime != state.crimes.end() && crime->fine > 0))
        return;
    if (crime == state.crimes.end())
        crime = state.crimes.insert(crime, {x, g});
    if (victim.dead())
        ++crime->murders;
    else
        ++crime->assaults;
    crime->fine += victim.dead() ? 50 : 5;
    if (f != g) {
        auto relation = state.relation(f, g);
        relation.opinion -= victim.dead() ? 25 : 5;
        change_relation(relation);
    }
    if (victim.dead()) {
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        std::erase_if(survivors, [&](auto *witness) {
            return witness == &attacker ||
                   glm::distance(witness->position(), victim.position()) > 16;
        });
        std::ranges::sort(survivors, {}, &Character::id);
        for (auto *witness : survivors) {
            if (collision.segment_blocked(witness->eye_position(), victim.eye_position(), 0))
                continue;
            if (!state.resents(witness->id().value, x))
                state.grudges.push_back({witness->id().value, x});
        }
    }
}
} // namespace lc1
