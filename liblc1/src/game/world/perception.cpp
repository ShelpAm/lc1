#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
namespace {
constexpr float perception = 16;

int row(float z)
{
    return static_cast<int>(std::floor(z / perception));
}

auto key(Contact const &contact)
{
    return std::pair{contact.row, contact.position.x};
}
} // namespace

AiContext::AiContext(GameWorld &world)
    : dialogs(&world.dialogs_), gravity(world.settings_.physics.gravity),
      lookup_([&world](CharacterId id) -> Character & { return world.character(id); }),
      world_(&world)
{
}

FormationDirective const *AiContext::order(CharacterId id) const
{
    auto it = std::ranges::lower_bound(orders_, id, {}, &FormationDirective::member);
    return it != orders_.end() && it->member == id ? &*it : nullptr;
}

glm::vec2 AiContext::player_move(CharacterId id) const
{
    auto const it = std::ranges::find(player_moves_, id, &std::pair<CharacterId, glm::vec2>::first);
    return it == player_moves_.end() ? glm::vec2{} : it->second;
}

Character const *AiContext::greeting_listener(Character const &speaker) const
{
    for (auto const &[id, player] : world_->players_)
        if (player.interaction_target == &speaker && player.greeting != Greeting::None)
            return player.character;
    return nullptr;
}

bool AiContext::arrest(Character const &actor, Character const &other) const
{
    return world_->enforces(actor, other);
}

bool AiContext::dueling(Character const &actor, Character const &other) const
{
    return world_->relations_.dueling(actor.id().value, other.id().value);
}

Weapon const *AiContext::weapon(unsigned id) const
{
    return world_->weapons_.at(id).get();
}

Weapon const *AiContext::sidearm(Character const &actor) const
{
    Weapon const *best = nullptr;
    for (auto const &[id, option] : world_->weapons_)
        if (option->definition().kind() == WeaponKind::Melee && actor.bag().quantity_of(id) &&
            (!best || id < best->definition().keyid()))
            best = option.get();
    return best;
}

void GameWorld::prepare_combat(float delta_seconds, WorldCollision const &collision)
{
    std::erase_if(warnings_, [&](auto const &entry) { return entry.second <= delta_seconds; });
    for (auto &[pair, remaining] : warnings_)
        remaining -= delta_seconds;
    std::erase_if(relations_.duels, [&](auto duel) {
        auto const &a = character(CharacterId{duel.first}),
                   &b = character(CharacterId{duel.second});
        return a.dead() || b.dead() || glm::distance(a.position(), b.position()) > 16;
    });
    for (auto &crime : relations_.crimes)
        crime.sentence = std::max(0.F, crime.sentence - delta_seconds);
    for (auto *actor : active_) {
        actor->set_detained(relations_.detained(actor->id().value));
    }
    std::erase_if(member_threats_, [&](auto const &entry) {
        auto [injured, attacker] = entry.first;
        if (!characters_.contains(injured) || !characters_.contains(attacker) ||
            entry.second >= combat_contact_seconds)
            return true;
        auto const &victim = character(CharacterId{injured});
        auto const &enemy = character(CharacterId{attacker});
        return !victim.can_act() || enemy.dead() || victim.party()->has_captive(victim.id()) ||
               (!enforces(enemy, victim) && !enforces(victim, enemy) &&
                !relations_.resents(attacker, injured) && !relations_.resents(injured, attacker));
    });
    personal_targets_.clear();
    for (auto g : relations_.grudges)
        personal_targets_.emplace_back(g.holder, g.target);
    for (auto d : relations_.duels) {
        personal_targets_.emplace_back(d.first, d.second);
        personal_targets_.emplace_back(d.second, d.first);
    }
    std::ranges::sort(personal_targets_);
    threats_.clear();
    for (auto &[pair, elapsed] : member_threats_) {
        elapsed += delta_seconds;
        auto const party = character(CharacterId{pair.first}).party()->keyid();
        threats_.push_back({party, pair.second, pair.first});
    }
    std::ranges::sort(threats_);
    peace_ = personal_targets_.empty() && member_threats_.empty() && relations_.raids.empty() &&
             std::ranges::none_of(relations_.crimes, [](auto c) { return c.fine > 0; }) &&
             conflicts_.empty() && std::ranges::none_of(relations_.diplomacy, [](auto r) {
                 return r.status == DiplomaticStatus::War;
             });
    bool const quiet = peace_ && std::ranges::none_of(parties_, [](auto const &entry) {
                           return entry.second.raid_zone().has_value();
                       });
    for (auto &[pair, conflict] : conflicts_)
        conflict.lost_contact += delta_seconds;

    std::erase_if(retaliations_, [&](auto const &entry) {
        auto const &[id, pursuit] = entry;
        if (schedule_time_ >= pursuit.until || !characters_.contains(id) ||
            !characters_.contains(pursuit.shooter.value))
            return true;
        auto const &victim = character(CharacterId{id});
        auto const &shooter = character(pursuit.shooter);
        return !victim.can_act() || !shooter.can_act() || shooter.debug_flying() ||
               !is_hostile(victim, shooter) ||
               collision.segment_blocked(victim.eye_position(), shooter.eye_position(), 0);
    });

    contacts_.clear();
    if (!quiet) {
        contacts_.reserve(active_.size());
        // In peacetime only raiders observe. Scheduling already marks every
        // raider and everyone within cell_size_ of one as local.
        bool const local_only = peace_ && cell_size_ >= perception;
        for (std::size_t i = 0; i < active_.size(); ++i) {
            if (local_only && !schedule_[active_indices_[i]].local)
                continue;
            auto const *actor = active_[i];
            if (!actor->can_act())
                continue;
            auto const position = actor->position();
            bool const captive = actor->party()->has_captive(actor->id());
            contacts_.push_back({actor, position, row(position.z),
                                 !actor->debug_flying() && !captive, actor->reacting_to_hit(),
                                 captive});
        }
        std::ranges::sort(contacts_, {}, key);
    }
}

void GameWorld::gather(Character const &actor, PerceptionBuffer &buffer,
                       WorldCollision const &collision)
{
    auto &result = buffer.view;
    auto const &zone = actor.party()->raid_zone();
    if ((peace_ && !zone) || actor.party()->has_captive(actor.id()))
        return;
    auto const *directive = ai_.order(actor.id());
    bool const formed = directive != nullptr;
    if (zone) {
        auto hit = retaliations_.find(actor.id().value);
        if (!formed && hit != retaliations_.end())
            result.retaliate = &character(hit->second.shooter);
        if (!result.retaliate && !zone->contains(actor.position()))
            return;
    }
    bool const choosing = !result.retaliate && actor.ai_controller();
    bool const defensive = actor.combat_behavior() == CombatBehavior::Defensive;
    auto &opposition = buffer.opposition;
    auto &candidates = buffer.candidates;
    auto const *party = actor.party();
    auto const id = actor.id().value;
    auto const personal = std::ranges::equal_range(personal_targets_, id, {}, &Relation::first);
    auto const threats =
        std::ranges::equal_range(threats_, party->keyid(), {}, &MemberThreat::party);
    bool const guard = std::ranges::contains(relations_.guards, id);
    bool const on_duty = guard_orders_.contains(id);
    bool const raider = zone || std::ranges::contains(relations_.raids, id, &Raid::raider);
    Party const *previous = nullptr;
    bool war = false;
    PartyConflict const *conflict = nullptr;
    candidates.clear();
    auto const position = actor.position();
    opposition.clear();
    auto const center_row = row(position.z);
    for (int band = center_row - 1; band <= center_row + 1; ++band) {
        auto it =
            std::ranges::lower_bound(contacts_, std::pair{band, position.x - perception}, {}, key);
        for (;
             it != contacts_.end() && it->row == band && it->position.x <= position.x + perception;
             ++it) {
            auto const *other = it->actor;
            float const distance = glm::distance(position, it->position);
            if (distance > perception)
                continue;
            // Morale counts local numbers even behind cover or outside the raid boundary.
            auto const *other_party = other->party();
            auto const target = other->id().value;
            bool individual = false;
            bool hostile = false;
            auto direct = std::ranges::subrange(threats.end(), threats.end());
            bool support = false;
            if (!it->captive && other != &actor) {
                individual = (!personal.empty() && std::ranges::binary_search(personal, target, {},
                                                                              &Relation::second)) ||
                             (guard && relations_.wanted(target, party->faction())) ||
                             (raider && raiding(actor, *other));
                hostile = individual;
                if (other_party != party) {
                    // Cache only party-wide facts. A grudge never changes another member's result.
                    if (previous != other_party) {
                        previous = other_party;
                        auto const found =
                            conflicts_.find(std::minmax(party->keyid(), other_party->keyid()));
                        conflict = found == conflicts_.end() ? nullptr : &found->second;
                        war =
                            conflict || relations_.at_war(party->faction(), other_party->faction());
                    }
                    if (!threats.empty())
                        direct =
                            std::ranges::equal_range(threats, target, {}, &MemberThreat::attacker);
                    support = !direct.empty() || conflict;
                    hostile = individual || war || !direct.empty() ||
                              (other_party->raid_zone() && raiding(*other, actor));
                }
            }
            if (it->counts_for_morale) {
                result.allies += other_party == party;
                if (zone || hostile)
                    opposition.push_back(other_party);
            }
            if (other == result.retaliate)
                result.shooter = &*it;
            if (other == &actor ||
                (zone && (!zone->contains(it->position) || other->debug_flying())))
                continue;
            if (distance < 2.5F && party == other_party)
                result.nearby_ally = true;
            bool const witness = !formed && distance < result.danger_distance && it->reacting;
            if (!hostile && !witness)
                continue;
            if (!hostile) {
                if (party != other_party &&
                    !collision.segment_blocked(actor.eye_position(), other->eye_position(), 0)) {
                    result.hazard = other;
                    result.danger_distance = distance;
                }
                continue;
            }
            Relation const pair = std::minmax(party->keyid(), other_party->keyid());
            bool const renew = support && conflict && conflict->lost_contact > 0 &&
                               (buffer.conflicts.empty() || buffer.conflicts.back() != pair);
            if (!direct.empty() || renew) {
                if (collision.segment_blocked(actor.eye_position(), other->eye_position(), 0))
                    continue;
                if (renew)
                    buffer.conflicts.push_back(pair);
            }
            for (auto const &threat : direct)
                buffer.threats.emplace_back(threat.victim, threat.attacker);
            if (!choosing)
                continue;
            candidates.push_back({&*it, distance, support, defensive && (individual || on_duty)});
        }
    }
    result.candidates = candidates;
    result.opposition = opposition;
    if (choosing)
        ai::rank_targets(actor, result, directive,
                         actor.ai_controller()->preferred_target(schedule_time_), collision);
}

Character const &AiContext::nearest_enemy(Character const &actor,
                                          FormationDirective const &directive) const
{
    auto const &group = *directive.group;
    auto const &leader = character(*actor.party()->leader());
    auto const *target = directive.enemy;
    auto best = glm::distance(actor.position(), target->position());
    auto pos = glm::vec2{actor.position().x, actor.position().z};
    for (auto *other : world_->characters_in({pos - best, pos + best})) {
        auto const d = glm::distance(actor.position(), other->position());
        if (d < best && world_->formation_enemy(group, leader, *other)) {
            best = d;
            target = other;
        }
    }
    return *target;
}
} // namespace lc1
