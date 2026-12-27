#include "lc1/game/ai/melee.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>
#include <numeric>
#include <unordered_set>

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
    if (!other.can_act() || party == leader.party() || party->has_captive(other.id()) ||
        relations.dueling(leader.id().value, other.id().value))
        return false;
    return world.is_hostile(leader, other) ||
           relations.relation(leader.party()->faction(), party->faction()).status ==
               DiplomaticStatus::Peace;
}
} // namespace

ActionResult GameWorld::issue_formation(Character &leader, FormationRequest const &request)
{
    auto &party = *leader.party();
    if (party.leader() != leader.id() || !leader.can_act() || request.number > 9)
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
    bool const selected = request.action != Assign && !request.members.empty();
    if (request.action == Disband) {
        if (selected)
            return ActionResult::Squad;
        for (auto const &g : groups)
            if (matches(g))
                party.clear_selection_orders(g.members);
        std::erase_if(groups, matches);
        return ActionResult::Done;
    }
    if (request.action == Assign || (!selected && groups.empty() && !request.number)) {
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
            party.clear_selection_orders(current->members);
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
    Formation view;
    std::span<Formation> targets = groups;
    if (selected) {
        std::unordered_set<std::uint32_t> seen;
        for (auto id : request.members) {
            auto it = characters_.find(id);
            if (it == characters_.end() || !party.can_command(leader, *it->second) ||
                it->second->dead() || !seen.insert(id).second)
                return ActionResult::Squad;
        }
        view = party.selection(request.members);
        targets = {&view, 1};
    }
    else if (request.number) {
        auto it = std::ranges::find_if(groups, matches);
        if (it == groups.end())
            return ActionResult::Squad;
        targets = {&*it, 1};
    }
    if (targets.empty())
        return ActionResult::Squad;
    if (request.action == AdjustLayout) {
        // Re-evaluate against the simulation roster, including earlier commands in this tick.
        for (auto const &g : targets) {
            auto const options = g.layout_options();
            if (!std::ranges::any_of(options, [&](auto option) {
                    return option.enabled && option.command == request.adjustment;
                }))
                return ActionResult::Layout;
        }
    }
    std::vector<glm::vec2> destinations;
    if (request.action == Order && targets.size() > 1) {
        float diameter = 0;
        for (auto const &unit : groups)
            for (auto id : unit.members)
                diameter = std::max(diameter, character(CharacterId{id}).half_width() * 2);
        destinations =
            deployment_centers(groups, request.point, request.yaw, request.columns, diameter);
    }
    std::size_t next = 0;
    for (auto &g : targets) {
        if (!selected && request.action != Commander)
            party.clear_selection_orders(g.members);
        auto const center = [&] {
            glm::vec2 sum{};
            for (auto id : g.members)
                sum += ground(character(CharacterId{id}).position());
            return sum / float(g.members.size());
        };
        switch (request.action) {
        case AdjustLayout:
            g.adjust(request.adjustment);
            break;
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
            if (g.shape == FormationShape::Unformed && g.order == FormationOrder::Move &&
                g.members.size() > 1) {
                // Remove crossed approaches once, then keep the assignment stable while moving.
                auto const slots = formation_slots(g, 0);
                std::vector<glm::vec2> starts;
                for (auto id : g.members)
                    starts.push_back(ground(character(CharacterId{id}).position()));
                bool changed;
                do {
                    changed = false;
                    for (std::size_t i = 0; i < slots.size(); ++i)
                        for (auto j = i + 1; j < slots.size(); ++j) {
                            // A negative dot product means swapping reduces total squared travel.
                            if (glm::dot(starts[i] - starts[j],
                                         slots[i].position - slots[j].position) < 0) {
                                std::swap(starts[i], starts[j]);
                                std::swap(g.members[i], g.members[j]);
                                changed = true;
                            }
                        }
                } while (changed);
            }
            break;
        }
        default:
            break;
        }
    }
    if (selected) {
        party.clear_selection_orders(view.members);
        for (auto id : view.members) {
            auto &member = character(CharacterId{id});
            if (member.companion_order() != CompanionOrder::Follow)
                member.ai_controller()->set_order(CompanionOrder::Follow);
        }
        party.selection_orders_.push_back(std::move(view));
    }
    return ActionResult::Done;
}

bool GameWorld::formation_enemy(Formation const &group, Character const &leader,
                                Character const &other) const
{
    return other.can_act() && other.party() != leader.party() &&
           (group.order != FormationOrder::Engage ||
            group.allows_pursuit(ground(other.position()), ground(leader.position()))) &&
           !relations_.dueling(leader.id().value, other.id().value) && is_hostile(leader, other);
}

void GameWorld::update_formations(float dt)
{
    using enum FormationOrder;
    ai_.orders_.clear();
    formation_approaches_.clear();
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    for (auto &[party_id, party] : parties_) {
        if (!party.leader() || (party.formations_.empty() && party.selection_orders_.empty()))
            continue;
        auto &leader = character(*party.leader());
        auto const leader_pos = ground(leader.position());
        float trailing = 0;
        std::unordered_set<std::uint32_t> detached;
        for (auto const &order : party.selection_orders_)
            detached.insert(order.members.begin(), order.members.end());
        for (auto &g : party.orders()) {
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
                    if (a.loadout().ranged())
                        return 3;
                    if (a.loadout().slots().contains(EquipmentType::Shield))
                        return 0;
                    if (a.loadout().main_hand_id() == game::spear.keyid)
                        return 1;
                    return 2;
                };
                if (!std::ranges::is_sorted(g.members, {}, rank))
                    std::ranges::stable_sort(g.members, {}, rank);
            }
            // Keep the original slots of the soldiers who stayed behind. Each soldier
            // contributes to exactly one active order, including morale and arrival.
            auto active = [&](auto id) { return !g.number || !detached.contains(id); };
            auto members = g.members | std::views::filter(active);
            glm::vec2 center{};
            unsigned count = 0;
            float radius = 0;
            for (auto id : members) {
                auto &member = actor(id);
                ++count;
                radius = std::max(radius, member.half_width());
                center += ground(member.position());
            }
            if (!count)
                continue;
            center /= float(count);
            bool const commanded =
                g.commander && active(g.commander) && !actor(g.commander).incapacitated() &&
                glm::distance(center, ground(actor(g.commander).position())) < 12;
            float const discipline = std::min(1.F, g.training + (commanded ? .25F : 0.F));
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
                    if (d < closest && formation_enemy(g, leader, *other)) {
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
            for (auto id : members) {
                auto &member = actor(id);
                member.adjust_morale(recovery - loss, discipline);
                g.morale += member.morale().value();
            }
            g.morale /= float(count);
            bool const routing = combat::routing(g.routing, g.morale, discipline);
            if (g.routing && !routing)
                g.order = Regroup;
            g.routing = routing;
            bool const unformed = g.shape == FormationShape::Unformed;
            bool const free_follow = unformed && g.order == Follow && !routing;
            auto const follow = g.order == Follow || g.order == Regroup;
            auto const attacking = g.order == Charge || g.order == Advance || g.order == Engage;
            glm::vec2 anchor{g.x, g.z};
            glm::vec2 march_velocity{};
            float turn_rate = 0;
            if (free_follow) {
                anchor = leader_pos;
                // Without ranks, remember the point where the leader set off.
                // A sustained retreat must also move soldiers already inside their spacing radius.
                if (leader.moving()) {
                    if (glm::distance(leader_pos, glm::vec2{g.leader_x, g.leader_z}) > 1.F)
                        march_velocity = ground(leader.velocity());
                }
                else {
                    g.leader_x = leader_pos.x;
                    g.leader_z = leader_pos.y;
                }
            }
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
                    // A walking leader can strafe or back up without changing the front.
                    // Scripted displacements without a walking pose still follow the path.
                    auto const facing = leader.moving() ? leader.body_yaw() : bearing(travel);
                    auto const turn = std::remainder(facing - g.yaw, 360.F);
                    auto const rotation = std::clamp(turn, -limit, limit);
                    g.yaw = std::remainder(g.yaw + rotation, 360.F);
                    auto const displacement = travel * (step / distance);
                    march += displacement;
                    if (dt > 0) {
                        march_velocity = displacement / dt;
                        turn_rate = glm::radians(rotation) / dt;
                    }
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
            auto slots =
                free_follow ? std::vector<FormationSlot>{} : formation_slots(g, 2 * radius);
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
            bool arrived = true;
            bool const strict = g.adherence.value() == FormationAdherence::Strict;
            auto &approaches = formation_approaches_.emplace_back();
            for (std::size_t i = 0; i < n; ++i) {
                if (!active(g.members[i]))
                    continue;
                auto &soldier = actor(g.members[i]);
                if (!soldier.ai_controller())
                    continue;
                auto &directive =
                    ai_.orders_.emplace_back(FormationDirective{.member = soldier.id(),
                                                                .group = &g,
                                                                .enemy = enemy,
                                                                .leader = leader_pos,
                                                                .approaches = &approaches});
                auto const pos = ground(soldier.position());
                auto const slot = free_follow ? FormationSlot{pos, heading(g.yaw), true} : slots[i];
                if (free_follow) {
                    // Ordinary companion movement owns following. Combat may still hold here.
                    bool const returning =
                        glm::distance(pos, leader_pos) > Formation::defense_radius;
                    directive.recall = returning;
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
                    directive.neighbours = NeighbourSpacing{nearest, separation};
                    if (returning)
                        continue;
                }
                auto const error = glm::distance(pos, slot.position);
                if (error > .5F)
                    arrived = false;
                FormationGoal goal{slot, g.kneel && slot.front && !g.routing,
                                   g.routing           ? Gait::Sprint
                                   : g.order == Charge ? ai::charge_gait(soldier, error)
                                   : !wall && (follow || g.order == Move || g.order == Hold ||
                                               g.order == Retreat || g.order == Engage)
                                       ? Gait::Run
                                       : Gait::Walk,
                                   wall && slot.front && !g.routing, discipline};
                if (follow && !routing) {
                    // A turn moves each file along a different arc around the march reference.
                    auto const arm = slot.position - glm::vec2{g.leader_x, g.leader_z};
                    goal.velocity = march_velocity + turn_rate * glm::vec2{arm.y, -arm.x};
                }
                directive.goal = goal;
                directive.error = error;
                directive.recall = g.returning() || g.order == Drill ||
                                   (strict && error > goal.stop_distance()) ||
                                   ((g.order == Follow || g.order == Hold || g.order == Engage) &&
                                    error > Formation::defense_radius);
            }
            if (arrived && !danger && g.order == Drill)
                g.training = std::min(1.F, g.training + dt / 120.F);
            if (arrived && !g.routing && !g.passage && g.returning()) {
                g.order = Hold;
                g.x = anchor.x;
                g.z = anchor.y;
            }
        }
    }
    std::ranges::sort(ai_.orders_, {}, &FormationDirective::member);
}
} // namespace lc1
