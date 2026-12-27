#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <cmath>
#include <queue>

namespace lc1 {
namespace {
glm::vec2 horizontal(glm::vec3 p)
{
    return {p.x, p.z};
}

glm::vec3 front(BuildSite const &site)
{
    constexpr std::array directions{glm::vec3{0, 0, 1}, glm::vec3{1, 0, 0}, glm::vec3{0, 0, -1},
                                    glm::vec3{-1, 0, 0}};
    return directions[site.turns];
}

bool owns(DefenseState const &state, BuildSite const &site)
{
    return site.town.value() == state.town && site.party == state.party;
}

bool available(Character const &guard)
{
    return guard.can_act() && guard.ai_controller() && !guard.party()->has_captive(guard.id());
}

bool sees(Character const &guard, Character const &other, float range,
          WorldCollision const &collision)
{
    return glm::distance(guard.position(), other.position()) <= range &&
           !collision.segment_blocked(guard.eye_position(), other.eye_position(), 0);
}
} // namespace

GuardDuty const *AiContext::guard_duty(CharacterId id) const
{
    if (!world_)
        return nullptr;
    auto const it = world_->guard_orders_.find(id.value);
    return it == world_->guard_orders_.end() ? nullptr : &it->second;
}

DefenseState &GameWorld::defense_for(BuildSite const &site)
{
    auto &states = construction_.defenses.value();
    auto it = std::ranges::find_if(states, [&](auto const &state) { return owns(state, site); });
    if (it != states.end())
        return *it;
    return states.emplace_back(DefenseState{.town = site.town.value(), .party = site.party});
}

void GameWorld::seed_garrison()
{
    // Only the first installation provisions a town. Loading a spent store never refills it.
    for (auto &site : construction_.sites) {
        if (!site.town.value() || !site.complete())
            continue;
        if (site.kind == BuildKind::Granary)
            site.contents.assign(20, game::grain.keyid);
        if (site.kind == BuildKind::Armory) {
            site.contents.assign(12, game::arrow.keyid);
            site.contents.insert(site.contents.end(), 8, game::stone.keyid);
            site.contents.insert(site.contents.end(), 4, game::wood.keyid);
        }
    }
    for (auto id : relations_.guards) {
        auto &actor = character(CharacterId{id});
        if (!available(actor))
            continue;
        BuildSite *post = nullptr;
        float nearest = 9;
        for (auto &site : construction_.sites) {
            if (!site.town.value() || !site.post() || !site.complete())
                continue;
            auto const deck = site.kind == BuildKind::ArrowTower ? 8.F : 0.F;
            if (std::abs(actor.position().y - site.y - deck) > 1)
                continue;
            float distance = glm::distance(horizontal(actor.position()), glm::vec2{site.x, site.z});
            if (distance < nearest) {
                nearest = distance;
                post = &site;
            }
        }
        if (post) {
            post->guards.value().push_back(id);
            defense_for(*post);
        }
    }
}

bool GameWorld::set_gate(BuildSite &site, bool open)
{
    if (site.open.value() == open)
        return true;
    if (!open) {
        for (auto const *person : character_roster_)
            if (!person->dead() && site.covers(person->position(), person->collision_body()))
                return false;
        if (campaign_)
            for (auto const &horse : campaign_->horses)
                if (!horse.dead() && site.covers(horse.position(), Horse::body))
                    return false;
    }
    site.open = open;
    sync_structures();
    return true;
}

void GameWorld::operate_defense(BuildSite &site, Character &actor, BuildAction action)
{
    if (action == BuildAction::Operate) {
        auto &state = defense_for(site);
        if (site.kind == BuildKind::Gate) {
            if (!state.town || state.phase < DefensePhase::Alarm)
                set_gate(site, !site.open.value());
        }
        else if (!site.lit.value()) {
            state.phase = std::max(state.phase, DefensePhase::Alarm);
            state.x = site.x;
            state.z = site.z;
            state.remaining = 30;
            site.lit = true;
        }
        return;
    }
    auto &party = *actor.party();
    auto &guards = site.guards.value();
    if (std::erase_if(guards, [&](unsigned id) {
            auto &member = character(CharacterId{id});
            if (!party.can_command(actor, member))
                return false;
            party.command(actor, member, CompanionOrder::Follow);
            return true;
        }))
        return;
    for (auto id : party.members()) {
        auto &member = character(id);
        if (!party.can_command(actor, member) ||
            member.companion_order() != CompanionOrder::Follow || !member.can_act() ||
            glm::distance(member.position(), actor.position()) > 12)
            continue;
        for (auto &other : construction_.sites) {
            std::erase(other.helpers, id.value);
            std::erase(other.guards.value(), id.value);
        }
        party.command(actor, member, CompanionOrder::Wait);
        guards.push_back(id.value);
    }
}

void GameWorld::alert_defense(BuildSite const &site, Character const &attacker)
{
    if (site.party == attacker.party()->keyid())
        return;
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    Character const *witness = nullptr;
    bool heard = false;
    for (auto const &post : construction_.sites) {
        if (post.party != site.party || post.town.value() != site.town.value())
            continue;
        for (auto id : post.guards.value()) {
            auto const &guard = character(CharacterId{id});
            if (!available(guard) || guard.party() == attacker.party())
                continue;
            heard |= glm::distance(guard.position(), attacker.position()) <= 25;
            if (sees(guard, attacker, 45, collision)) {
                witness = &guard;
                break;
            }
        }
        if (witness)
            break;
    }
    if (!witness && !heard)
        return;
    auto &state = defense_for(site);
    unsigned const offender = attacker.id().value;
    bool const escalate =
        !site.complete() || (witness && (is_hostile(*witness, attacker) ||
                                         (state.warned && state.suspect == offender)));
    state.x = attacker.position().x;
    state.z = attacker.position().z;
    if (state.phase < DefensePhase::Alarm && !escalate) {
        state.phase = DefensePhase::Investigate;
        state.remaining = 12;
        state.warned = witness != nullptr;
        state.suspect = offender;
        return;
    }
    state.remaining = 30;
    state.phase = std::max(state.phase, DefensePhase::Alarm);
    if (!site.complete()) {
        state.phase = std::max(state.phase, DefensePhase::Breach);
        state.breach = site.id;
    }
    if (!witness)
        return;
    state.suspect = offender;
    if (is_hostile(*witness, attacker))
        return;
    if (site.town.value() && std::ranges::contains(relations_.guards, witness->id().value)) {
        auto const faction = witness->party()->faction();
        auto &crimes = relations_.crimes;
        auto it = std::ranges::find_if(
            crimes, [&](auto const &c) { return c.offender == offender && c.faction == faction; });
        if (it == crimes.end())
            it = crimes.insert(it, {offender, faction});
        ++it->assaults;
        it->fine += 10;
    }
    else {
        conflicts_[std::minmax(witness->party()->keyid(), attacker.party()->keyid())].lost_contact =
            0;
    }
}

namespace {
glm::vec3 tower_waypoint(BuildSite const &tower, std::span<BuildSite *const> sites, glm::vec3 feet,
                         bool descending)
{
    auto const deck = tower.position() + glm::vec3{0, 8, 0};
    BuildSite const *stairs = nullptr;
    float nearest = 32;
    for (auto *site : sites) {
        if (!site->complete() || site->kind != BuildKind::WallStairs)
            continue;
        auto const landing = site->position() - front(*site) * 8.F;
        float const distance = glm::distance(landing, tower.position());
        if (distance < nearest) {
            nearest = distance;
            stairs = site;
        }
    }
    if (!stairs)
        return descending ? feet : deck;
    auto const direction = front(*stairs);
    auto const foot = stairs->position() + direction * 8.5F;
    auto const landing = stairs->position() - direction * 8.F + glm::vec3{0, 8, 0};
    if (descending) {
        // Approach the top from the walk, then follow the centre of the flight.
        auto const offset = feet - landing;
        auto const along = glm::dot(offset, direction);
        auto const lateral = std::abs(offset.x * direction.z - offset.z * direction.x);
        if (along < -1.5F || lateral > .65F)
            return landing - direction;
        return foot;
    }
    // Foot support reaches full height before the body clears the last step.
    // Walk past the edge before turning across the parapet.
    if (feet.y >= deck.y - .1F && glm::dot(feet - landing, direction) < -.45F)
        return deck;
    if (feet.y < stairs->y + .2F && glm::distance(feet, foot) > 1)
        return foot;
    return landing - direction;
}

// Find street corners once per destination. Continuous collision and the usual AI
// steering still resolve the actual steps, slopes, props and passing characters.
std::vector<glm::vec2> street_route(Continent const &continent, Terrain const &terrain,
                                    glm::vec3 start, glm::vec3 goal)
{
    auto const origin = glm::ivec2(glm::floor(glm::min(horizontal(start), horizontal(goal)))) - 24;
    auto const size =
        glm::ivec2(glm::ceil(glm::max(horizontal(start), horizontal(goal)))) - origin + 25;
    if (size.x > 320 || size.y > 320)
        return {};
    std::vector<int> parent(size.x * size.y, -1);
    auto index = [&](glm::ivec2 p) { return p.y * size.x + p.x; };
    auto cell = [&](int i) { return glm::ivec2{i % size.x, i / size.x}; };
    auto block = [&](glm::vec3 min, glm::vec3 max) {
        if (max.y <= start.y + .3F || min.y >= start.y + 1.85F)
            return;
        auto a = glm::max(glm::ivec2(glm::ceil(horizontal(min) - .42F)) - origin, glm::ivec2{0});
        auto b = glm::min(glm::ivec2(glm::floor(horizontal(max) + .42F)) - origin, size - 1);
        for (int y = a.y; y <= b.y; ++y)
            for (int x = a.x; x <= b.x; ++x)
                parent[index({x, y})] = -2;
    };
    for (auto const &box : continent.blocks())
        if (box.solid)
            block(box.min, box.max);
    for (auto const &box : terrain.structures())
        block(box.min, box.max);
    auto const first = index(glm::ivec2(glm::round(horizontal(start))) - origin);
    auto const target = glm::ivec2(glm::round(horizontal(goal))) - origin;
    std::queue<int> visit;
    visit.push(first);
    parent[first] = first;
    int best = first;
    auto distance = [&](int i) {
        auto d = cell(i) - target;
        return d.x * d.x + d.y * d.y;
    };
    while (!visit.empty()) {
        auto const current = visit.front();
        visit.pop();
        if (distance(current) < distance(best))
            best = current;
        if (cell(current) == target)
            break;
        for (auto step : {1, -1, size.x, -size.x}) {
            auto const next = current + step;
            if (next >= 0 && next < int(parent.size()) && parent[next] == -1 &&
                std::abs(cell(current).x - cell(next).x) <= 1) {
                parent[next] = current;
                visit.push(next);
            }
        }
    }
    std::vector<glm::vec2> corners;
    for (int i = best, previous_step = 0; i != first; i = parent[i]) {
        if (i - parent[i] != previous_step)
            corners.emplace_back(cell(i) + origin);
        previous_step = i - parent[i];
    }
    return corners;
}
} // namespace

void GameWorld::post_guard(Character &guard, glm::vec3 goal, bool run,
                           WorldCollision const &collision)
{
    guard.wake();
    auto const id = guard.id().value;
    auto &intent = guard_orders_[id].intent;
    auto const feet = guard.position();
    auto &route = guard_routes_[id];
    auto const p = horizontal(feet);
    if (glm::distance(horizontal(goal), p) < .45F)
        return;
    if (route.revision != geometry_revision_ || glm::distance(route.goal, goal) > 1.F ||
        schedule_time_ >= route.retry) {
        route = {goal, {}, geometry_revision_, schedule_time_ + 6};
        glm::vec3 const offset{0, 1, 0};
        if (std::abs(goal.y - feet.y) < 1 &&
            collision.segment_blocked(feet + offset, goal + offset, .32F))
            route.path = street_route(continent_, terrain_, feet, goal);
    }
    while (!route.path.empty() && glm::distance(p, route.path.back()) <= .4F)
        route.path.pop_back();
    auto const delta = (route.path.empty() ? horizontal(goal) : route.path.back()) - p;
    intent.move = glm::normalize(delta);
    intent.remaining_distance = glm::length(delta);
    intent.face_movement = true;
    intent.gait = run ? Gait::Run : Gait::Walk;
}

void GameWorld::update_defenses(float dt)
{
    using enum BuildKind;
    using enum DefensePhase;
    guard_orders_.clear();
    repairers_.clear();
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    auto &states = construction_.defenses.value();
    for (auto &site : construction_.sites) {
        std::erase_if(site.guards.value(), [&](unsigned id) {
            auto const &actor = character(CharacterId{id});
            return actor.dead() || actor.party()->has_captive(actor.id()) ||
                   (site.party && site.party != actor.party()->keyid()) ||
                   actor.companion_order() == CompanionOrder::Follow;
        });
        if (!site.guards.value().empty() || (site.kind == Stable && site.complete()))
            defense_for(site);
    }
    std::erase_if(states, [&](auto const &state) {
        return std::ranges::none_of(construction_.sites,
                                    [&](auto const &site) { return owns(state, site); });
    });
    for (auto &state : states) {
        struct Station {
            BuildSite *post;
            Character *guard;
            unsigned slot;
        };

        std::vector<Station> roster;
        std::vector<BuildSite *> sites;
        BuildSite *keep = nullptr, *barracks = nullptr, *training = nullptr, *gate = nullptr;
        BuildSite *repair = nullptr;
        unsigned gaps = 0;
        for (auto &site : construction_.sites) {
            if (!owns(state, site))
                continue;
            sites.push_back(&site);
            unsigned slot = 0;
            for (auto id : site.guards.value()) {
                auto &guard = character(CharacterId{id});
                if (available(guard))
                    roster.push_back({&site, &guard, slot++});
            }
            bool const gap = !site.complete() && !site.durability.value();
            if (gap && (site.kind == StoneWall || site.kind == Gate || site.kind == ArrowTower ||
                        site.kind == Wall))
                ++gaps;
            if (site.wall() && site.needs_work() && (gap || site.complete()) &&
                (!repair || (gap && repair->complete()) || site.id == state.breach))
                repair = &site;
            if (!site.complete())
                continue;
            switch (site.kind) {
            case Keep:
                keep = &site;
                break;
            case Barracks:
                barracks = &site;
                break;
            case TrainingGround:
                training = &site;
                break;
            case Gate:
                gate = &site;
                break;
            default:
                break;
            }
        }
        state.guards = static_cast<unsigned>(roster.size());
        auto const was_alarm = state.phase >= Alarm;
        state.remaining = std::max(0.F, state.remaining - dt);
        auto const scan = schedule_time_ == 0 ||
                          std::floor(schedule_time_ * 2) != std::floor((schedule_time_ + dt) * 2);
        if (scan) {
            Character const *enemy = nullptr;
            float closest = 60;
            for (auto [post, guard, slot] : roster) {
                float const radius =
                    post->complete() && (post->kind == WatchPost || post->kind == Beacon ||
                                         post->kind == ArrowTower)
                        ? 55.F
                        : 25.F;
                for (auto const *other : character_roster_) {
                    auto const distance = glm::distance(guard->position(), other->position());
                    if (distance >= closest || distance > radius || !other->can_act() ||
                        other->debug_flying() || !is_hostile(*guard, *other) ||
                        collision.segment_blocked(guard->eye_position(), other->eye_position(), 0))
                        continue;
                    enemy = other;
                    closest = distance;
                }
                if (state.phase == Investigate && !state.warned && state.suspect &&
                    sees(*guard, character(CharacterId{state.suspect}), radius, collision))
                    state.warned = true;
            }
            if (enemy) {
                state.suspect = enemy->id().value;
                state.x = enemy->position().x;
                state.z = enemy->position().z;
                state.phase = Alarm;
                state.remaining = 30;
            }
        }
        if (state.breach) {
            auto it = std::ranges::find(construction_.sites, state.breach, &BuildSite::id);
            if (it == construction_.sites.end() || !it->needs_work()) {
                state.breach = 0;
                if (it != construction_.sites.end())
                    ++state.repaired;
            }
        }
        if (repair && !repair->complete() && !roster.empty() &&
            (state.phase >= Alarm || std::ranges::any_of(roster, [&](auto const &s) {
                 return glm::distance(s.guard->position(), repair->position()) < 30;
             }))) {
            state.breach = repair->id;
            if (state.phase < Alarm) {
                state.x = repair->x;
                state.z = repair->z;
            }
            state.remaining = 30;
            state.phase = keep && gaps >= 2 ? Retreat : Breach;
        }
        else if (!state.remaining) {
            state.phase = Quiet;
            state.suspect = 0;
            state.warned = false;
        }
        else if (state.phase >= Breach) {
            state.phase = Alarm;
        }
        bool const alarm = state.phase >= Alarm;
        for (auto *site : sites) {
            if (!site->complete())
                continue;
            if (site->kind == Beacon || site->kind == Bell)
                site->lit = alarm;
            if (site->kind == Gate && !roster.empty() && (alarm || was_alarm))
                set_gate(*site, !alarm);
        }
        auto supply = [&](BuildKind store, auto accept) {
            for (auto *site : sites) {
                if (site->kind != store || !site->complete())
                    continue;
                auto it = std::ranges::find_if(site->contents, accept);
                if (it != site->contents.end()) {
                    site->contents.erase(it);
                    return true;
                }
            }
            return false;
        };
        auto food = [](unsigned item) {
            return item == game::grain.keyid || item == game::meal.keyid;
        };
        state.supply_time -= dt;
        state.drill_time -= dt;
        bool const resupply = state.supply_time <= 0;
        bool const drill = state.drill_time <= 0;
        if (resupply)
            state.supply_time = 5;
        if (drill)
            state.drill_time = 30;
        if (campaign_ && drill) {
            for (auto *site : sites) {
                if (site->kind != Stable || !site->complete())
                    continue;
                for (auto &horse : campaign_->horses) {
                    if (!horse.dead() && !horse.rider && horse.health.value().lost &&
                        glm::distance(horse.position(), site->position()) < 5 &&
                        supply(Granary, food))
                        horse.health.value().lost = std::max(0.F, horse.health.value().lost - 10);
                }
            }
        }
        Character *investigator = nullptr;
        if (state.phase == Investigate) {
            float nearest = 55;
            for (auto const &station : roster) {
                if (station.post->kind == ArrowTower)
                    continue;
                auto distance = glm::distance(horizontal(station.guard->position()),
                                              glm::vec2{state.x, state.z});
                if (distance < nearest) {
                    investigator = station.guard;
                    nearest = distance;
                }
            }
        }
        Character *worker = nullptr;
        if (repair && state.phase != Retreat && state.phase != Investigate &&
            (repair->complete() || state.breach == repair->id)) {
            float nearest = 300;
            for (auto [post, guard, slot] : roster) {
                if (post->kind == ArrowTower && post->complete())
                    continue;
                auto const d = glm::distance(guard->position(), repair->position());
                if (d < nearest) {
                    worker = guard;
                    nearest = d;
                }
            }
            if (worker && !repair->can_progress() &&
                !supply(Armory, [&](unsigned item) { return repair->supply(item); }))
                worker = nullptr;
        }
        unsigned line = 0;
        for (auto [post, guard, slot] : roster) {
            auto &order = guard_orders_[guard->id().value];
            auto const p = guard->position();
            auto const lane = float(int(line++ % 7) - 3) * 1.15F;
            auto goal = post->position();
            auto const forward = front(*post);
            auto const side = glm::vec3{forward.z, 0, -forward.x};
            if (resupply && guard->loadout().ranged() && !guard->archery().ammunition(guard->bag()))
                supply(Armory, [&](unsigned item) {
                    return game::ammunition(item) &&
                           guard->bag().add(*game::find_resource(item), 1);
                });
            if (guard == worker) {
                auto const box = repair->bounds();
                goal = glm::clamp(p, box.min, box.max);
                goal.y = repair->y;
                if (repair->covers(p, guard->collision_body())) {
                    goal = repair->position() -
                           front(*repair) *
                               (glm::length(front(*repair) * (box.max - box.min)) * .5F + .8F);
                }
                else if (repair->reachable(guard->eye_position(), collision)) {
                    goal = p;
                    repairers_[repair->id] = guard->id();
                }
                else {
                    auto const offset = horizontal(p - goal);
                    if (glm::length(offset) > .8F)
                        goal += glm::normalize(glm::vec3{offset.x, 0, offset.y}) * .8F;
                }
            }
            else if (state.phase == Retreat) {
                auto const outward = front(*keep);
                auto const flank = glm::vec3{outward.z, 0, -outward.x};
                goal = keep->position() + outward * (6.F + float(line / 7)) + flank * lane;
                order.withdraw = glm::distance(goal, p) > 4;
                if (post->kind == ArrowTower && p.y > post->y + .2F)
                    goal = tower_waypoint(*post, sites, p, true);
            }
            else if (post->kind == ArrowTower && post->complete()) {
                auto const deck = goal.y + 8;
                if (p.y >= deck - .1F &&
                    glm::all(glm::lessThan(glm::abs(horizontal(p - goal)), glm::vec2{4.55F}))) {
                    order.tower = guard->loadout().ranged();
                    goal = p;
                    if (state.suspect && alarm) {
                        auto const &target = character(CharacterId{state.suspect});
                        if (target.can_act() && is_hostile(*guard, target) &&
                            sees(*guard, target, 48, collision))
                            order.target = target.id();
                    }
                }
                else {
                    goal = tower_waypoint(*post, sites, p, false);
                }
            }
            else if (alarm || guard == investigator) {
                if (state.phase == Breach) {
                    auto const outward = front(*repair);
                    goal = repair->position() - outward * 3.F +
                           glm::vec3{outward.z, 0, -outward.x} * lane;
                }
                else if (alarm && gate && (post->kind == Gate || post->kind == Barracks))
                    goal = gate->position() - front(*gate) * 2.F + glm::vec3{lane, 0, 0};
                else
                    goal = {state.x + lane, post->y, state.z};
            }
            else {
                bool const relief =
                    post->guards.value().size() > 1 && (slot + unsigned(local_hour_ / 6)) % 2;
                if (relief && barracks && (post->kind == WatchPost || post->kind == Gate))
                    goal = barracks->position() + front(*barracks) * 4.6F + glm::vec3{lane, 0, 0};
                else if (training &&
                         (post->kind == TrainingGround || (post->kind == Barracks && relief)))
                    goal = training->position() + glm::vec3{lane, 0, 0};
                else if (post->kind == Gate)
                    goal += side * (slot % 2 ? 4.F : -4.F) - forward * 1.5F;
                else if (post->kind == Barracks || post->kind == Keep)
                    goal += forward * (post->kind == Keep ? 6.F : 4.6F) + side * lane;
                else if (post->kind == Beacon || post->kind == WatchPost)
                    goal +=
                        side * (std::fmod(schedule_time_, 20.) < 10 ? -3.F : 3.F) + forward * 1.75F;
                if (drill && training && glm::distance(p, training->position()) < 4 &&
                    supply(Granary, food)) {
                    if (guard->loadout().ranged())
                        guard->practice_archery();
                    guard->adjust_morale(.05F, .01F);
                }
                else if (drill && barracks && glm::distance(p, barracks->position()) < 6 &&
                         supply(Granary, food))
                    guard->adjust_morale(.1F);
            }
            post_guard(*guard, goal, alarm || guard == investigator, collision);
        }
        state.arrows = state.stone = state.grain = 0;
        for (auto *store : sites)
            if (store->complete() && (store->kind == Granary || store->kind == Armory))
                for (unsigned item : store->contents) {
                    state.arrows += game::ammunition(item);
                    state.stone += item == game::stone.keyid;
                    state.grain += food(item);
                }
    }
}
} // namespace lc1
