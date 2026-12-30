#include "lc1/game/world/construction.hpp"
#include "lc1/error.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace lc1 {
namespace {
bool overlaps(BuildBox a, BuildBox b)
{
    return glm::all(glm::lessThan(a.min, b.max)) && glm::all(glm::greaterThan(a.max, b.min));
}

// A quarter turn maps the local front (+Z) to the right (+X).
BuildBox placed_box(BuildSite const &site, glm::vec3 center, glm::vec3 size)
{
    if (site.turns % 2) {
        center = {center.z, center.y, -center.x};
        std::swap(size.x, size.z);
    }
    if (site.turns >= 2) {
        center.x = -center.x;
        center.z = -center.z;
    }
    center += site.position();
    return {center - size * .5F, center + size * .5F};
}
} // namespace

bool BuildCost::valid(BuildKind kind) const
{
    return seconds > 0 && std::isfinite(seconds) &&
           (stone_kind(kind) ? !wood && stone.value() : wood && !stone.value());
}

BuildCost ConstructionSettings::cost(BuildKind kind) const
{
    switch (kind) {
    case BuildKind::Chest:
        return chest;
    case BuildKind::Campfire:
        return campfire;
    case BuildKind::Tent:
        return tent;
    case BuildKind::Fence:
        return fence;
    case BuildKind::Wall:
        return wall;
    case BuildKind::StoneWall:
        return stone_wall;
    case BuildKind::Gate:
        return gate;
    case BuildKind::WatchPost:
        return watch_post;
    case BuildKind::Beacon:
        return beacon;
    case BuildKind::Barricade:
        return barricade;
    case BuildKind::Ditch:
        return ditch;
    case BuildKind::ArrowTower:
        return arrow_tower;
    case BuildKind::WallStairs:
        return wall_stairs;
    case BuildKind::Barracks:
        return barracks;
    case BuildKind::Stable:
        return stable;
    case BuildKind::TrainingGround:
        return training_ground;
    case BuildKind::Armory:
        return armory;
    case BuildKind::Granary:
        return granary;
    case BuildKind::Keep:
        return keep;
    case BuildKind::Bell:
        return bell;
    }
    throw Error("unknown construction type");
}

void Construction::seed_walls(Continent const &continent, BuildCost cost)
{
    if (walls_initialized.value())
        return;
    // Old saves can already contain party sites. Keep their IDs and allocate
    // the initial city defenses from the same persistent sequence.
    for (auto const &run : continent.city_walls()) {
        auto const extent = run.bounds.max - run.bounds.min;
        unsigned const axis = extent.y > extent.x;
        int const count = std::max(1, int(std::round(extent[axis] / 10.F)));
        float const step = extent[axis] / count;
        auto center = (run.bounds.min + run.bounds.max) * .5F;
        for (int i = 0; i < count; ++i) {
            center[axis] = run.bounds.min[axis] + (i + .5F) * step;
            sites.push_back({.id = next_id++,
                             .party = 0,
                             .kind = BuildKind::StoneWall,
                             .x = center.x,
                             .y = 0,
                             .z = center.y,
                             .turns = run.turns,
                             .cost = cost,
                             .delivered = cost.quantity(),
                             .work = cost.seconds,
                             .town = std::to_underlying(run.town),
                             .span = step});
        }
    }
    walls_initialized = true;
}

void Construction::seed_defenses(Continent const &continent, ConstructionSettings const &settings)
{
    if (defenses_initialized.value())
        return;
    // Earlier saves only distinguished X and Z wall runs. Move their merlons
    // to the outside while retaining ownership, damage and repair progress.
    for (auto &site : sites) {
        if (site.kind != BuildKind::StoneWall || !site.town.value())
            continue;
        glm::vec2 const center{site.x, site.z};
        for (auto const &run : continent.city_walls())
            if (std::to_underlying(run.town) == site.town.value() &&
                glm::all(glm::greaterThanEqual(center, run.bounds.min)) &&
                glm::all(glm::lessThanEqual(center, run.bounds.max))) {
                site.turns = run.turns;
                break;
            }
    }
    for (auto const &layout : continent.defenses()) {
        auto const cost = settings.cost(layout.kind);
        auto const height = continent.ground_height({layout.x, layout.z});
        if (!height)
            throw Error("no ground at defense site ({}, {}) for town {}", layout.x, layout.z,
                        layout.town);
        BuildSite const site{.id = next_id,
                             .party = 0,
                             .kind = layout.kind,
                             .x = layout.x,
                             .y = *height,
                             .z = layout.z,
                             .turns = layout.turns,
                             .cost = cost,
                             .delivered = cost.quantity(),
                             .work = cost.seconds,
                             .town = layout.town,
                             .open = layout.kind == BuildKind::Gate};
        // An older player camp may already occupy a newly authored lot.
        if (std::ranges::any_of(sites, [&](auto const &existing) {
                return existing.party && overlaps(site.bounds(), existing.bounds());
            }))
            continue;
        sites.push_back(site);
        ++next_id;
    }
    defenses_initialized = true;
}

bool BuildSite::post() const
{
    using enum BuildKind;
    return kind == Gate || kind == WatchPost || kind == Beacon || kind == ArrowTower ||
           kind == Barracks || kind == TrainingGround || kind == Keep || kind == Stable;
}

bool BuildSite::storage() const
{
    return kind == BuildKind::Chest || kind == BuildKind::Armory || kind == BuildKind::Granary;
}

bool BuildSite::can_store(unsigned item_id) const
{
    auto const *item = game::find_resource(item_id);
    if (!item)
        return false;
    if (kind == BuildKind::Granary)
        return item == &game::grain || item == &game::meal;
    if (kind == BuildKind::Armory)
        return item->category == game::ResourceCategory::Equipment || game::ammunition(item_id) ||
               item == &game::wood || item == &game::stone;
    return kind == BuildKind::Chest;
}

unsigned BuildSite::material_id() const
{
    return stone() ? game::stone.keyid : game::wood.keyid;
}

unsigned BuildSite::remaining_material() const
{
    if (!complete())
        return cost.quantity() - delivered;
    auto const deficit = 100.F - std::max(durability.value(), repair_limit.value());
    return static_cast<unsigned>(std::ceil(deficit * cost.quantity() / 100.));
}

float BuildSite::remaining_seconds() const
{
    return complete() ? cost.seconds * (100.F - durability.value()) / 100.F : cost.seconds - work;
}

bool BuildSite::supply(unsigned item, unsigned count)
{
    if (item != material_id() || !count || count > remaining_material())
        return false;
    if (complete()) {
        auto const paid = std::max(durability.value(), repair_limit.value());
        repair_limit = std::min(100.F, paid + 100.F * count / cost.quantity());
    }
    else
        delivered += count;
    return true;
}

void BuildSite::damage(float amount)
{
    durability = std::max(0.F, durability.value() - amount);
    repair_limit = std::max(0.F, repair_limit.value() - amount);
    if (!durability.value()) {
        // Retain the footprint and owner so the gap can be rebuilt in place.
        delivered = 0;
        work = 0;
        helpers.clear();
        open = false;
        lit = false;
    }
}

BuildBox BuildSite::bounds() const
{
    glm::vec3 size{};
    switch (kind) {
    case BuildKind::Chest:
        size = {1.2F, .82F, .8F};
        break;
    case BuildKind::Campfire:
        size = {1, .42F, 1};
        break;
    case BuildKind::Tent:
        size = {2.6F, 2.2F, 3};
        break;
    case BuildKind::Fence:
        size = {2, 1.2F, .2F};
        break;
    case BuildKind::Wall:
        size = {2, 2.4F, .3F};
        break;
    case BuildKind::StoneWall:
        size = {length(), 8, 4};
        break;
    case BuildKind::Gate:
        // The town arch already has stone jambs. Player gates include their own frame.
        size = town.value() ? glm::vec3{12, 6, .5F} : glm::vec3{14, 10, 4};
        break;
    case BuildKind::WatchPost:
        size = {4, 4, 4};
        break;
    case BuildKind::Beacon:
        size = {2, 4, 2};
        break;
    case BuildKind::Barricade:
        size = {6, 1.5F, 1.2F};
        break;
    case BuildKind::Ditch:
        size = {10, 1, 3};
        break;
    case BuildKind::ArrowTower:
        size = {10, 19, 10};
        break;
    case BuildKind::WallStairs:
        size = {4, 8, 16};
        break;
    case BuildKind::Barracks:
        size = {10, 6, 7};
        break;
    case BuildKind::Stable:
        size = {8, 4, 5};
        break;
    case BuildKind::TrainingGround:
        size = {8, 2, 6};
        break;
    case BuildKind::Armory:
    case BuildKind::Granary:
        size = {6, 5, 5};
        break;
    case BuildKind::Keep:
        size = {12, 12, 10};
        break;
    case BuildKind::Bell:
        size = {2, 3, 2};
        break;
    }
    return placed_box(*this, {0, size.y * .5F, 0}, size);
}

std::vector<BuildBox> BuildSite::merlons() const
{
    if (kind != BuildKind::StoneWall)
        return {};
    constexpr glm::vec3 size{2.4F, 1.5F, .9F};
    auto const offset = length() * .25F;
    return {placed_box(*this, {-offset, 8.75F, 1.55F}, size),
            placed_box(*this, {offset, 8.75F, 1.55F}, size)};
}

namespace {
BuildBox gate_leaf(BuildSite const &site)
{
    return placed_box(site, {0, 3, 0}, {12, 6, .5F});
}

// Movement, support and melee all see the same openings and stair treads.
void visit_solids(BuildSite const &site, auto emit)
{
    using enum BuildKind;
    auto part = [&](glm::vec3 center, glm::vec3 size) { emit(placed_box(site, center, size)); };
    auto posts = [&](float width, float depth, float bottom, float top, float side) {
        for (float x : {-1.F, 1.F})
            for (float z : {-1.F, 1.F})
                part({x * (width - side) * .5F, (bottom + top) * .5F, z * (depth - side) * .5F},
                     {side, top - bottom, side});
    };
    switch (site.kind) {
    case Ditch:
        break; // The excavation is part of the terrain.
    case Tent:
        for (float x : {-.975F, .975F})
            part({x, 1.1F, 0}, {.55F, 2.2F, 3});
        break;
    case Gate:
        if (!site.town.value()) {
            for (float x : {-6.5F, 6.5F})
                part({x, 3, 0}, {1, 6, 4});
            part({0, 8, 0}, {14, 4, 4});
        }
        if (!site.open.value())
            emit(gate_leaf(site));
        break;
    case ArrowTower:
        part({0, 4, 0}, {10, 8, 10});
        posts(10, 10, 8, 13, .4F);
        part({0, 16, 0}, {10, 6, 10});
        break;
    case WallStairs:
        for (int i = 0; i < 32; ++i) {
            float const height = (i + 1) * .25F;
            part({0, height * .5F, 7.75F - i * .5F}, {4, height, .5F});
        }
        break;
    case WatchPost:
        posts(4, 4, 0, 3, .28F);
        part({0, 3.5F, 0}, {4, 1, 4});
        break;
    case Stable:
        posts(8, 5, 0, 3.2F, .28F);
        part({0, 3.6F, 0}, {8, .8F, 5});
        for (float x : {-3.9F, 3.9F})
            part({x, .7F, 0}, {.2F, 1.4F, 5});
        part({0, .7F, -2.4F}, {8, 1.4F, .2F});
        break;
    case TrainingGround:
        for (float x : {-2.1F, 0.F, 2.1F})
            part({x, 1, -2.5F}, {1.4F, 2, .65F});
        break;
    case StoneWall:
        emit(site.bounds());
        for (auto box : site.merlons())
            emit(box);
        break;
    default:
        emit(site.bounds());
        break;
    }
}
} // namespace

std::optional<float> BuildSite::intersect(glm::vec3 from, glm::vec3 to, float radius) const
{
    auto test = [&](BuildBox box) {
        return segment_box_fraction(from, to, box.min - glm::vec3{radius},
                                    box.max + glm::vec3{radius});
    };
    auto first = test(bounds());
    if (!complete() || kind == BuildKind::Ditch)
        return first;
    if (kind == BuildKind::StoneWall) {
        if (std::max(from.y, to.y) + radius >= bounds().max.y)
            for (auto box : merlons())
                if (auto hit = test(box); hit && (!first || *hit < *first))
                    first = hit;
    }
    else if (first) {
        first.reset();
        visit_solids(*this, [&](BuildBox box) {
            if (auto hit = test(box); hit && (!first || *hit < *first))
                first = hit;
        });
    }
    return first;
}

namespace {
// Sample inside the footprint even for walls thinner than a terrain cell.
unsigned support(BuildBox box, WorldCollision const &collision)
{
    unsigned count = 0;
    for (float x : {.05F, .5F, .95F})
        for (float z : {.05F, .5F, .95F}) {
            auto p = glm::mix(box.min, box.max, glm::vec3{x, 0, z});
            if (collision.terrain_below(p + glm::vec3{0, .14F, 0}, .36F, 0))
                ++count;
        }
    return count;
}

} // namespace

bool BuildSite::supported(WorldCollision const &collision) const
{
    if (kind == BuildKind::Ditch && complete())
        return true;
    return support(bounds(), collision) >= 9 * collision.minimum_support();
}

bool BuildSite::covers(glm::vec3 feet, CharacterBody const &body) const
{
    auto radius = glm::vec3{body.half_width, 0, body.half_width};
    BuildBox const body_box{feet - radius, feet + radius + glm::vec3{0, body.height, 0}};
    if (kind == BuildKind::Gate && complete())
        return overlaps(gate_leaf(*this), body_box);
    if (overlaps(bounds(), body_box))
        return true;
    return kind == BuildKind::StoneWall && feet.y >= bounds().max.y &&
           std::ranges::any_of(merlons(), [&](BuildBox box) { return overlaps(box, body_box); });
}

bool BuildSite::reachable(glm::vec3 eye, WorldCollision const &collision) const
{
    auto box = bounds();
    auto nearest = glm::clamp(eye, box.min, box.max);
    return glm::distance(nearest, eye) <= 2.6F &&
           !collision.segment_blocked(eye, glm::mix(eye, nearest, .98F), 0);
}

Placement check_placement(BuildSite &site, glm::vec3 feet, WorldCollision const &collision,
                          std::span<BuildSite const> sites)
{
    if (!(glm::distance(site.position(), feet) <= 8.F))
        return Placement::OutOfReach;
    auto ground = collision.terrain_below(site.position() + glm::vec3{0, 1, 0}, 2, 0);
    if (!ground)
        return Placement::Uneven;
    site.y = ground->height;
    auto box = site.bounds();
    if (support(box, collision) < 9)
        return Placement::Uneven;
    auto extent = box.max - box.min;
    if (std::ranges::any_of(sites, [&](auto const &s) { return overlaps(box, s.bounds()); }) ||
        !collision.can_fit(site.position() + glm::vec3{0, .14F, 0},
                           glm::vec2{extent.x, extent.z} * .5F, extent.y - .14F))
        return Placement::Obstructed;
    return Placement::Ready;
}

std::vector<BuildBox> Construction::collision_boxes() const
{
    std::vector<BuildBox> boxes;
    for (auto const &site : sites)
        if (site.complete())
            visit_solids(site, [&](BuildBox box) { boxes.push_back(box); });
    return boxes;
}

void GameWorld::sync_structures()
{
    terrain_.set_structures(construction_.collision_boxes());
}

bool GameWorld::dig_ditch(BuildSite const &site)
{
    // A shallow capsule follows the trench line. Save the modified terrain
    // normally so backfilled sections do not get dug out again on reload.
    auto const center = site.position() + glm::vec3{0, .5F, 0};
    auto const axis = site.turns % 2 ? glm::vec3{0, 0, 3.75F} : glm::vec3{3.75F, 0, 0};
    return !edit_terrain({center - axis, center + axis, 1.5F, 10}).empty();
}

void GameWorld::drop_contents(BuildSite &site)
{
    if (site.contents.empty())
        return;
    WorldCollision const collision{continent_, {}, {}, &terrain_};
    auto ground = collision.terrain_below(site.position(), std::numeric_limits<float>::max(), 0);
    for (auto item : site.contents)
        dropped_items_.push_back({item, {site.x, ground ? ground->height : site.y, site.z}});
    site.contents.clear();
}

void GameWorld::check_building_support()
{
    WorldCollision const collision{continent_, {}, {}, &terrain_};
    bool breached = false;
    for (auto &site : construction_.sites) {
        if (site.work == 0 || site.supported(collision))
            continue;
        drop_contents(site);
        if (site.kind >= BuildKind::StoneWall && site.wall()) {
            breached |= site.complete();
            site.damage(100);
        }
    }
    auto removed = std::erase_if(construction_.sites, [&](BuildSite const &site) {
        return !(site.kind >= BuildKind::StoneWall && site.wall()) && !site.supported(collision);
    });
    if (removed || breached)
        sync_structures();
}

void GameWorld::construct(float dt)
{
    hammer_phases_.clear();
    auto &sites = construction_.sites;
    std::vector<std::pair<unsigned, float>> ditches;
    auto work = [&](BuildSite &site, Character &actor, WorldCollision const &collision) {
        if (!site.can_progress() || !actor.can_act() || !actor.on_ground() || actor.moving() ||
            actor.engaged() || actor.reacting_to_hit() || actor.melee().active() ||
            actor.preparing_attack() || actor.debug_flying() || dialogs_.find(actor) ||
            !site.reachable(actor.eye_position(), collision))
            return;
        if (site.complete()) {
            site.durability = std::min(site.repair_limit.value(),
                                       site.durability.value() + dt * 100.F / site.cost.seconds);
            hammer_phases_[actor.id().value] = std::fmod(site.remaining_seconds() * 2.F, 1.F);
            return;
        }
        if (site.kind >= BuildKind::StoneWall && !site.supported(collision))
            return;
        auto next = std::min(site.work_limit(), site.work + dt);
        if (next >= site.cost.seconds) {
            for (auto *person : character_roster_)
                if (!person->dead() && site.covers(person->position(), person->collision_body()))
                    return;
            if (campaign_)
                for (auto const &horse : campaign_->horses)
                    if (!horse.dead() && site.covers(horse.position(), Horse::body))
                        return;
        }
        if (next >= site.cost.seconds && site.kind == BuildKind::Ditch)
            ditches.emplace_back(site.id, site.work);
        site.work = next;
        hammer_phases_[actor.id().value] = std::fmod(site.work * 2.F, 1.F);
        if (site.complete() && site.kind != BuildKind::Ditch) {
            site.durability = 100.F;
            if (site.kind == BuildKind::Gate)
                site.open = true;
            sync_structures();
        }
    };
    for (auto &[id, player] : players_) {
        auto &controls = player.controls;
        if (!controls.build)
            continue;
        auto &input = *controls.build;
        auto const action = std::exchange(input.action, BuildAction::None);
        auto &actor = *player.character;
        if (!actor.can_act() || actor.debug_flying() || actor.reacting_to_hit() ||
            dialogs_.find(actor) || actor.engaged() || actor.melee().active())
            continue;
        auto &party = *actor.party();
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        if (action == BuildAction::Place) {
            if (input.turns >= 4)
                continue;
            BuildSite site{construction_.next_id,
                           party.keyid(),
                           input.kind,
                           input.point.x,
                           input.point.y,
                           input.point.z,
                           input.turns,
                           settings_.construction.cost(input.kind)};
            if (check_placement(site, actor.position(), collision, sites) != Placement::Ready)
                continue;
            sites.push_back(site);
            ++construction_.next_id;
            continue;
        }
        auto it = std::ranges::find(sites, input.site, &BuildSite::id);
        if (it == sites.end() || !it->can_work(party.keyid()))
            continue;
        auto &site = *it;
        if (!site.reachable(actor.eye_position(), collision)) {
            if (action != BuildAction::None || input.hammer)
                player.feedback.show(ActionResult::Distance);
            continue;
        }
        auto &bag = actor.bag();
        if (action == BuildAction::Remove) {
            if (site.town.value())
                continue;
            auto const spent = static_cast<unsigned>(
                std::ceil(double(site.work) / site.cost.seconds * site.cost.quantity()));
            if (!site.contents.empty()) {
                player.feedback.show(ActionResult::Busy);
                continue;
            }
            auto const refund = site.delivered - (site.complete() && site.kind == BuildKind::Tent
                                                      ? 0
                                                      : std::min(spent, site.delivered));
            if (refund && !bag.add(*game::find_resource(site.material_id()), refund)) {
                player.feedback.show(ActionResult::Capacity);
                continue;
            }
            for (auto id : site.guards.value()) {
                auto &guard = character(CharacterId{id});
                if (party.can_command(actor, guard))
                    party.command(actor, guard, CompanionOrder::Follow);
            }
            bool const solid = site.complete();
            sites.erase(it);
            if (solid)
                sync_structures();
            continue;
        }
        if (site.complete() &&
            ((action == BuildAction::Operate &&
              (site.kind == BuildKind::Gate || site.kind == BuildKind::Beacon ||
               site.kind == BuildKind::Bell)) ||
             (action == BuildAction::Assign && site.post() && !site.needs_work()))) {
            operate_defense(site, actor, action);
            continue;
        }
        if (site.storage() && !site.needs_work()) {
            if (!site.can_store(input.item))
                continue;
            auto const *item = game::find_resource(input.item);
            if (action == BuildAction::Deliver) {
                if (site.contents.size() == BuildSite::chest_capacity)
                    player.feedback.show(ActionResult::Capacity);
                else if (bag.remove(*item, 1))
                    site.contents.push_back(input.item);
                else
                    player.feedback.show(ActionResult::Stock);
            }
            if (action == BuildAction::Take && !site.town.value()) {
                auto entry = std::ranges::find(site.contents, input.item);
                if (entry == site.contents.end())
                    player.feedback.show(ActionResult::Stock);
                else if (bag.add(*item, 1))
                    site.contents.erase(entry);
                else
                    player.feedback.show(ActionResult::Capacity);
            }
            continue;
        }
        if (action == BuildAction::Deliver && site.remaining_material()) {
            auto const &material = *game::find_resource(site.material_id());
            auto count = std::min(site.remaining_material(), bag.quantity_of(material.keyid));
            if (site.supply(material.keyid, count))
                bag.remove(material, count);
            else
                player.feedback.show(ActionResult::Stock);
        }
        if (action == BuildAction::Assign && site.needs_work() && party.leader() == actor.id()) {
            auto const unassigned = std::erase_if(
                site.helpers, [&](auto member) { return character({member}).party() == &party; });
            if (!unassigned)
                for (auto member : party.members()) {
                    auto &npc = character(member);
                    if (!party.can_command(actor, npc) || !npc.can_act() ||
                        !site.reachable(npc.eye_position(), collision))
                        continue;
                    for (auto &other : sites) {
                        std::erase(other.helpers, member.value);
                        std::erase(other.guards.value(), member.value);
                    }
                    party.command(actor, npc, CompanionOrder::Wait);
                    site.helpers.push_back(member.value);
                }
        }
        if (input.hammer && controls.movement == glm::vec2{} && !player.pruning)
            work(site, actor, collision);
    }
    for (auto &site : sites) {
        auto const guard = repairers_.find(site.id);
        if (site.helpers.empty() && guard == repairers_.end())
            continue;
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        if (guard != repairers_.end())
            work(site, character(guard->second), collision);
        std::erase_if(site.helpers, [&](unsigned id) {
            auto &npc = character({id});
            if (npc.dead() || !site.can_work(npc.party()->keyid()) ||
                npc.companion_order() != CompanionOrder::Wait || !npc.ai_controller())
                return true;
            work(site, npc, collision);
            return false;
        });
        if (!site.needs_work())
            site.helpers.clear();
    }
    // Excavation checks foundations and can remove sites. Finish all player
    // and helper iterations before editing, then resolve each job by ID.
    for (auto [id, previous] : ditches) {
        auto it = std::ranges::find(sites, id, &BuildSite::id);
        if (it != sites.end() && !dig_ditch(*it))
            it->work = previous;
    }
}
} // namespace lc1
