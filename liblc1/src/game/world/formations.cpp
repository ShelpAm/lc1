#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>
#include <numeric>

namespace lc1 {
namespace {
glm::vec2 ground(glm::vec3 point)
{
    return {point.x, point.z};
}

float bearing(glm::vec2 v)
{
    return glm::degrees(std::atan2(-v.x, -v.y));
}

glm::vec2 heading(float yaw)
{
    return {-std::sin(glm::radians(yaw)), -std::cos(glm::radians(yaw))};
}

bool can_target(GameWorld const &world, Character const &leader, Character const &other)
{
    auto const *party = other.party();
    auto const &relations = world.relations();
    if (other.dead() || other.detained() || party == leader.party() ||
        party->has_captive(other.id()) || relations.dueling(leader.id().value, other.id().value))
        return false;
    return world.is_hostile(leader, other) ||
           relations.relation(leader.party()->faction(), party->faction()).status ==
               DiplomaticStatus::Peace;
}
} // namespace

ActionResult GameWorld::issue_formation(Character &leader, FormationRequest const &request)
{
    auto &party = *leader.party();
    if (party.leader() != leader.id() || leader.dead() || leader.detained() || request.number > 9)
        return ActionResult::Leader;
    if (request.target && request.action == FormationAction::Order) {
        auto it = characters_.find(request.target);
        if (it == characters_.end() || !can_target(*this, leader, *it->second))
            return ActionResult::Target;
    }
    auto &groups = party.formations_;
    auto const origin = ground(leader.position());
    auto const matches = [&](Formation const &g) {
        return !request.number || request.number == g.number;
    };
    using enum FormationAction;
    if (request.action == Disband) {
        std::erase_if(groups, matches);
        return ActionResult::Done;
    }
    if (request.action == Assign || (groups.empty() && !request.number)) {
        Formation group{.number = request.number ? request.number : 1,
                        .yaw = leader.body_yaw(),
                        .leader_x = origin.x,
                        .leader_z = origin.y};
        for (auto id : party.members()) {
            auto &actor = character(id);
            if (!party.can_command(leader, actor) || actor.dead() ||
                (!request.members.empty() && !std::ranges::contains(request.members, id.value)))
                continue;
            group.members.push_back(id.value);
        }
        if (group.members.empty())
            return ActionResult::Squad;
        if (auto current = std::ranges::find(groups, group.number, &Formation::number);
            current != groups.end()) {
            group.adherence = current->adherence;
            group.shape = current->shape;
            group.spacing = current->spacing;
            group.columns = current->columns;
            group.depth = current->depth;
            group.wedge_angle = current->wedge_angle;
            group.training = current->training;
            group.routing = current->routing;
            if (std::ranges::contains(group.members, current->commander))
                group.commander = current->commander;
            groups.erase(current);
        }
        for (auto id : group.members)
            party.command(leader, character(CharacterId{id}), CompanionOrder::Follow);
        groups.push_back(std::move(group));
        std::ranges::sort(groups, {}, &Formation::number);
        if (request.action == Assign)
            return ActionResult::Done;
    }
    if (std::ranges::none_of(groups, matches))
        return ActionResult::Squad;
    if (request.action == AdjustLayout) {
        // Re-evaluate against the simulation roster, including earlier commands in this tick.
        for (auto const &g : groups)
            if (matches(g)) {
                auto const options = g.layout_options();
                if (!std::ranges::any_of(options, [&](auto option) {
                        return option.enabled && option.command == request.adjustment;
                    }))
                    return ActionResult::Layout;
            }
        for (auto &g : groups)
            if (matches(g))
                g.adjust(request.adjustment);
        return ActionResult::Done;
    }
    std::vector<glm::vec2> destinations;
    if (!request.number && request.action == Order && groups.size() > 1) {
        float diameter = 0;
        for (auto const &unit : groups)
            for (auto id : unit.members)
                diameter = std::max(diameter, character(CharacterId{id}).half_width() * 2);
        destinations =
            deployment_centers(groups, request.point, request.yaw, request.columns, diameter);
    }
    std::size_t next = 0;
    for (auto &g : groups) {
        if (!matches(g))
            continue;
        auto const center = [&] {
            glm::vec2 sum{};
            for (auto id : g.members)
                sum += ground(character(CharacterId{id}).position());
            return sum / float(g.members.size());
        };
        switch (request.action) {
        case Adherence:
            g.adherence = request.adherence;
            break;
        case Shape:
            if (g.shape != request.shape) {
                if (g.shape == FormationShape::Unformed && g.order == FormationOrder::Follow) {
                    g.leader_x = origin.x;
                    g.leader_z = origin.y;
                    g.yaw = leader.body_yaw();
                }
                g.shape = request.shape;
                g.depth = 0U;
                g.wedge_angle = 90;
                g.columns = 0;
            }
            if (request.columns)
                g.set_width(request.columns);
            break;
        case Commander:
            if (!request.target || std::ranges::contains(g.members, request.target))
                g.commander = request.target;
            break;
        case Spacing:
            g.spacing = std::clamp(request.spacing, .8F, 4.F);
            break;
        case Width:
            g.set_width(request.columns);
            break;
        case Kneel:
            g.kneel = request.enabled;
            break;
        case Lob:
            g.lob = request.enabled;
            break;
        case Focus:
            g.focus = request.enabled;
            if (!request.enabled && g.order == FormationOrder::Hold)
                g.target = 0;
            break;
        case Fire:
            g.fire = request.enabled;
            break;
        case Face:
            g.yaw = request.yaw;
            break;
        case Order: {
            g.order = request.order;
            g.target = request.target;
            auto point = destinations.empty() ? request.point : destinations[next++];
            if (g.order == FormationOrder::Hold || g.order == FormationOrder::Drill) {
                point = center();
                auto current = formation_slots(g, 0);
                glm::vec2 offset{};
                for (auto const &slot : current)
                    offset += slot.position - glm::vec2{g.x, g.z};
                point -= offset / float(current.size());
            }
            if (g.order == FormationOrder::Regroup || g.order == FormationOrder::Follow) {
                g.leader_x = origin.x;
                g.leader_z = origin.y;
                g.yaw = leader.body_yaw();
            }
            if (g.order == FormationOrder::Move || g.order == FormationOrder::Advance ||
                g.order == FormationOrder::Retreat) {
                g.yaw = request.yaw;
                if (request.columns)
                    g.set_width(request.columns);
            }
            g.x = point.x;
            g.z = point.y;
            break;
        }
        default:
            break;
        }
    }
    return ActionResult::Done;
}

void GameWorld::update_formations(float dt)
{
    using enum FormationOrder;
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    for (auto &[party_id, party] : parties_) {
        if (!party.leader() || party.formations_.empty())
            continue;
        auto &leader = character(*party.leader());
        auto const leader_pos = ground(leader.position());
        float trailing = 0;
        for (auto &g : party.formations_) {
            auto actor = [&](unsigned id) -> Character & { return character(CharacterId{id}); };
            // Fill each vacancy from the nearest surviving rear rank, leaving other slots stable.
            auto const initial = g.members.size();
            for (std::size_t i = 0; i < g.members.size();) {
                if (!actor(g.members[i]).dead()) {
                    ++i;
                    continue;
                }
                auto const vacancy = actor(g.members[i]).position();
                auto const replacement = std::min_element(
                    g.members.begin() + i + 1, g.members.end(), [&](auto a, auto b) {
                        auto distance = [&](auto id) {
                            return actor(id).dead() ? std::numeric_limits<float>::infinity()
                                                    : glm::distance(vacancy, actor(id).position());
                        };
                        return distance(a) < distance(b);
                    });
                if (replacement == g.members.end() || actor(*replacement).dead()) {
                    g.members.resize(i);
                    break;
                }
                g.members[i] = *replacement;
                g.members.erase(replacement);
            }
            auto const losses = initial - g.members.size();
            if (g.members.empty())
                continue;
            bool const commander_lost =
                g.commander && !std::ranges::contains(g.members, g.commander);
            if (commander_lost)
                g.commander = 0;
            auto const n = g.members.size();
            auto const wall = g.shape == FormationShape::ShieldWall;
            if (wall || g.shape == FormationShape::Square) {
                auto rank = [&](auto id) {
                    auto &a = actor(id);
                    if (a.main_hand() && a.main_hand()->definition().kind() == WeaponKind::Ranged)
                        return 3;
                    if (a.equipment().contains(EquipmentType::Shield))
                        return 0;
                    if (a.main_hand() && a.main_hand()->definition().keyid() == game::spear.keyid)
                        return 1;
                    return 2;
                };
                if (!std::ranges::is_sorted(g.members, {}, rank))
                    std::ranges::stable_sort(g.members, {}, rank);
            }
            glm::vec2 center{};
            float radius = 0;
            for (auto id : g.members) {
                auto &member = actor(id);
                radius = std::max(radius, member.half_width());
                center += ground(member.position());
            }
            center /= float(n);
            bool const commanded =
                g.commander && !actor(g.commander).detained() &&
                glm::distance(center, ground(actor(g.commander).position())) < 12;
            float const discipline = std::min(1.F, g.training + (commanded ? .25F : 0.F));
            auto hostile = [&](Character const &enemy) {
                return !enemy.dead() && !enemy.detained() && enemy.party() != &party &&
                       (g.order != Engage ||
                        g.allows_pursuit(ground(enemy.position()), leader_pos)) &&
                       !relations_.dueling(leader.id().value, enemy.id().value) &&
                       is_hostile(leader, enemy);
            };
            Character *enemy = nullptr;
            if (g.target) {
                auto it = characters_.find(g.target);
                if (it != characters_.end() && can_target(*this, leader, *it->second))
                    enemy = it->second.get();
                else
                    g.target = 0;
            }
            if (!enemy) {
                float closest = 30;
                for (auto *other : characters_in({center - closest, center + closest})) {
                    float const d = glm::distance(ground(other->position()), center);
                    if (d < closest && hostile(*other)) {
                        enemy = other;
                        closest = d;
                    }
                }
            }
            auto const danger = enemy && glm::distance(ground(enemy->position()), center) < 16;
            float const loss = float(losses) / float(initial) * (1.6F - .6F * g.training) +
                               (commander_lost ? .25F : 0.F);
            float const recovery =
                danger ? 0.F : dt * (commanded ? .045F : .022F) * (g.order == Regroup ? 2.F : 1.F);
            g.morale = 0;
            for (auto id : g.members) {
                auto &member = actor(id);
                member.adjust_morale(recovery - loss, discipline);
                g.morale += member.morale();
            }
            g.morale /= float(n);
            bool const routing = combat::routing(g.routing, g.morale, discipline);
            if (g.routing && !routing)
                g.order = Regroup;
            g.routing = routing;
            bool const unformed = g.shape == FormationShape::Unformed;
            bool const free_follow = unformed && g.order == Follow && !routing;
            auto const follow = g.order == Follow || g.order == Regroup;
            auto const attacking = g.order == Charge || g.order == Advance || g.order == Engage;
            glm::vec2 anchor{g.x, g.z};
            if (free_follow)
                anchor = leader_pos;
            else if (follow) {
                // Only travel outside the slack moves the ranks and pays for a turn.
                constexpr float slack = 1.F;
                constexpr float degrees_per_meter = 30.F;
                glm::vec2 march{g.leader_x, g.leader_z};
                auto const travel = leader_pos - march;
                auto const distance = glm::length(travel);
                if (distance > slack) {
                    auto const step = distance - slack;
                    auto const limit = step * degrees_per_meter;
                    auto const turn = std::remainder(bearing(travel) - g.yaw, 360.F);
                    g.yaw = std::remainder(g.yaw + std::clamp(turn, -limit, limit), 360.F);
                    march += travel * (step / distance);
                    g.leader_x = march.x;
                    g.leader_z = march.y;
                }
                anchor = march - heading(g.yaw) * (std::max(leader.companion_stop_distance(),
                                                            leader.half_width() + radius + .3F) +
                                                   (unformed ? 0.F : trailing));
            }
            else if (enemy && attacking) {
                auto const toward = ground(enemy->position()) - center;
                if (glm::length(toward) > .1F)
                    g.yaw = bearing(toward);
                if (g.order != Engage)
                    anchor = ground(enemy->position()) -
                             heading(g.yaw) * (radius + enemy->half_width() + .12F);
            }
            if (g.routing) {
                auto away = enemy ? center - ground(enemy->position()) : -heading(g.yaw);
                if (glm::length(away) < .1F)
                    away = -heading(g.yaw);
                anchor = center + glm::normalize(away) * 8.F;
            }
            // Narrow the moving ranks at a blocked cross-section, keeping authored width intact.
            g.passage = 0;
            auto slots = formation_slots(g, 2 * radius);
            if (!unformed && n > 1 &&
                (follow || g.order == Move || g.order == Retreat || attacking)) {
                auto const forward = heading(g.yaw);
                glm::vec2 const side{-forward.y, forward.x};
                float half = 0;
                for (auto slot : slots)
                    half = std::max(half,
                                    std::abs(glm::dot(slot.position - glm::vec2{g.x, g.z}, side)));
                auto const height = actor(g.members.front()).position().y + .85F;
                auto const route = anchor - center;
                // Probe both sides before the front rank reaches a doorway. A single
                // tree on one flank needs a local sidestep, not a change of formation.
                float const distance = glm::length(route);
                auto const travel = distance > .01F ? route / distance : forward;
                auto const ahead = std::min(distance, 6.F);
                for (float step = 0; step <= ahead; step += 1.F) {
                    auto const section = center + travel * step;
                    auto blocked = [&](float sign) {
                        auto const edge = section + sign * side * half;
                        return collision.segment_blocked({section.x, height, section.y},
                                                         {edge.x, height, edge.y}, radius);
                    };
                    if (half > 0 && blocked(-1) && blocked(1)) {
                        g.passage = 1;
                        slots = formation_slots(g, 2 * radius);
                        break;
                    }
                }
            }
            if (follow || g.routing || (enemy && attacking && g.order != Engage)) {
                float rear = 0;
                for (auto &slot : slots) {
                    auto const relative = slot.position - glm::vec2{g.x, g.z};
                    rear = std::max(rear, -glm::dot(relative, heading(g.yaw)));
                    slot.position = anchor + relative;
                }
                if (follow && !unformed) {
                    if (!g.passage &&
                        (g.shape == FormationShape::Circle || g.shape == FormationShape::Square)) {
                        anchor -= heading(g.yaw) * rear;
                        for (auto &slot : slots)
                            slot.position -= heading(g.yaw) * rear;
                        rear *= 2;
                    }
                    trailing += rear + 2 * radius + 1;
                }
            }
            if (g.passage) {
                // Keep the nearest soldiers in front in the passage without changing roster order.
                std::vector<std::size_t> order(n);
                std::iota(order.begin(), order.end(), 0);
                auto const forward = heading(g.yaw);
                std::ranges::stable_sort(order, std::greater{}, [&](auto i) {
                    return glm::dot(ground(actor(g.members[i]).position()), forward);
                });
                auto file = slots;
                for (std::size_t rank = 0; rank < n; ++rank)
                    slots[order[rank]] = file[rank];
            }
            // Advance a common front rather than sending fast units straight to the enemy.
            if (!unformed && g.order == Advance && !g.routing) {
                glm::vec2 mean{};
                for (auto const &slot : slots)
                    mean += slot.position;
                auto const travel = mean / float(n) - center;
                auto const distance = glm::length(travel);
                if (distance > 1.5F) {
                    auto const shift = travel * ((distance - 1.5F) / distance);
                    for (auto &slot : slots)
                        slot.position -= shift;
                }
            }
            g.volley = std::max(0.F, g.volley - dt);
            bool fired = false, arrived = true;
            bool const strict = g.adherence.value() == FormationAdherence::Strict;
            MeleeContext melee{
                .training = g.training, .hold_position = strict, .nearby_ally = n > 1};
            for (std::size_t i = 0; i < n; ++i) {
                auto &soldier = actor(g.members[i]);
                auto *ai = soldier.ai_controller();
                if (!ai)
                    continue;
                auto slot = slots[unformed ? 0 : i];
                auto const pos = ground(soldier.position());
                if (free_follow) {
                    // Ordinary companion movement owns following. Combat may still hold here.
                    bool const returning =
                        glm::distance(pos, leader_pos) > Formation::defense_radius;
                    if (returning)
                        ai->disengage();
                    // Read neighbours before anyone moves. They can make room for one
                    // another, but only the leader anchors the group.
                    float const spacing = soldier.companion_stop_distance();
                    float const reach = 2.F * spacing;
                    float nearest = reach;
                    glm::vec2 separation{};
                    for (auto const *other : characters_in({pos - reach, pos + reach})) {
                        if (other == &soldier || other == &leader || other->party() != &party ||
                            other->dead() || other->companion_order() != CompanionOrder::Follow ||
                            other->position().y >= soldier.position().y + soldier.height() ||
                            soldier.position().y >= other->position().y + other->height())
                            continue;
                        auto const away = pos - ground(other->position());
                        auto const gap = glm::length(away);
                        nearest = std::min(nearest, gap);
                        if (gap > 0 && gap < spacing)
                            separation += away * (.5F * (spacing - gap) / gap);
                    }
                    auto const toward = leader_pos - pos;
                    float const distance = glm::length(toward);
                    float const slack = std::clamp(reach - nearest, 0.F, spacing);
                    float const radius = std::max(1.75F * spacing + slack,
                                                  soldier.half_width() + leader.half_width());
                    // Bound the correction so even the last soldier in a crowd catches up.
                    auto step = separation / std::max(1.F, glm::length(separation));
                    if (distance > radius)
                        step += toward * ((distance - radius) / distance);
                    ai->follow_unformed(step);
                    if (returning)
                        continue;
                    slot.position = pos;
                }
                else if (unformed && n > 1) {
                    // Stop anywhere within the destination area, without assigning ranks.
                    auto const offset = pos - slot.position;
                    float const extent = radius * std::sqrt(float(n)) * 1.5F;
                    slot.position += offset * (extent / std::max(extent, glm::length(offset)));
                }
                if (unformed)
                    slot.facing = heading(g.yaw);
                auto const error = glm::distance(pos, slot.position);
                if (error > .5F)
                    arrived = false;
                FormationGoal goal{slot, g.kneel && slot.front && !g.routing,
                                   g.routing           ? Gait::Run
                                   : g.order == Charge ? Gait::Sprint
                                   : !wall && (follow || g.order == Move || g.order == Hold ||
                                               g.order == Retreat || g.order == Engage)
                                       ? Gait::Run
                                       : Gait::Walk,
                                   wall && slot.front && !g.routing, discipline};
                // A recalled soldier must close the gap before autonomous combat can resume.
                if (g.returning() || g.order == Drill || (strict && error > goal.stop_distance()) ||
                    ((g.order == Follow || g.order == Hold || g.order == Engage) &&
                     error > Formation::defense_radius)) {
                    ai->position_in_formation(goal);
                    continue;
                }
                // Without focus fire each archer may choose the nearest enemy to their own slot.
                auto *shot_target = enemy;
                if (enemy && !g.focus.value() && !g.target && soldier.main_hand() &&
                    soldier.main_hand()->definition().kind() == WeaponKind::Ranged) {
                    float best = glm::distance(soldier.position(), enemy->position());
                    for (auto *other : characters_in({pos - best, pos + best})) {
                        float d = glm::distance(soldier.position(), other->position());
                        if (d < best && hostile(*other)) {
                            best = d;
                            shot_target = other;
                        }
                    }
                }
                archer_loadout(soldier, enemy ? glm::distance(soldier.position(), enemy->position())
                                              : 1000.F);
                auto *weapon = soldier.main_hand();
                auto const ranged = weapon && weapon->definition().kind() == WeaponKind::Ranged;
                if (!strict && !g.routing && !g.target && ai->engaged())
                    continue;
                float const reach = weapon && weapon->definition().kind() == WeaponKind::Melee
                                        ? weapon->definition().property().range
                                        : soldier.unarmed_reach();
                auto const distance =
                    enemy ? glm::distance(soldier.position(), enemy->position()) : 0;
                if (!g.routing && enemy && !soldier.detained() && !soldier.dead()) {
                    bool const defend_in_place =
                        !g.allows_pursuit(ground(shot_target->position()), leader_pos);
                    if (ranged && (!defend_in_place || error <= .5F) && g.fire &&
                        (!g.volley || soldier.bow_draw()) &&
                        aim_bow(soldier, *shot_target, collision, g.lob.value())) {
                        if (strict || defend_in_place)
                            ai->fight_in_place(goal);
                        if (soldier.bow_draw().value_or(0) >= 1.F)
                            fired = true;
                        continue;
                    }
                    else if (!ranged && g.allows_pursuit(ground(enemy->position()), leader_pos) &&
                             ((!strict && (g.order == Charge || g.order == Engage)) ||
                              distance <= reach * .85F + enemy->half_width())) {
                        ai->engage(*enemy, CombatResponse::Support, collision,
                                   g.order == Charge ? Gait::Sprint : Gait::Run, melee);
                        if (melee.attackers++ == 0 && distance > 0)
                            melee.approach = (enemy->position() - soldier.position()) / distance;
                        if (strict)
                            ai->fight_in_place(goal);
                        continue;
                    }
                }
                auto &destination = goal.slot;
                if (enemy && ranged && g.fire && !g.routing && g.order != Retreat &&
                    distance > .01F) {
                    auto offset = ground(enemy->position()) - ground(soldier.position());
                    if (glm::length(offset) > .01F)
                        destination.facing = glm::normalize(offset);
                }
                if (!free_follow)
                    ai->position_in_formation(goal);
            }
            if (fired)
                g.volley = std::max(0.F, settings_.character.attack_cooldown_seconds -
                                             bow_profile(game::bow.keyid).draw_time);
            if (arrived && !danger && g.order == Drill)
                g.training = std::min(1.F, g.training + dt / 120.F);
            if (arrived && !g.routing && !g.passage && g.returning()) {
                g.order = Hold;
                g.x = anchor.x;
                g.z = anchor.y;
            }
        }
        std::erase_if(party.formations_, [](auto const &g) { return g.members.empty(); });
    }
}
} // namespace lc1
