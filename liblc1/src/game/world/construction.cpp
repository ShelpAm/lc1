#include "lc1/game/world/construction.hpp"
#include "lc1/error.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace lc1 {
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
    }
    throw Error("unknown construction type");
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
    }
    if (turns % 2)
        std::swap(size.x, size.z);
    auto low = position() - glm::vec3{size.x, 0, size.z} * .5F;
    return {low, low + size};
}

namespace {
bool overlaps(BuildBox a, BuildBox b)
{
    return glm::all(glm::lessThan(a.min, b.max)) && glm::all(glm::greaterThan(a.max, b.min));
}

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

bool BuildSite::covers(glm::vec3 feet, CharacterBody const &body) const
{
    auto radius = glm::vec3{body.half_width, 0, body.half_width};
    return overlaps(bounds(), {feet - radius, feet + radius + glm::vec3{0, body.height, 0}});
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

void GameWorld::sync_structures()
{
    std::vector<BuildBox> boxes;
    for (auto const &site : construction_.sites) {
        if (!site.complete())
            continue;
        auto box = site.bounds();
        if (site.kind == BuildKind::Tent) {
            // Open canvas shelter. Leave a clear aisle between the two sloping sides.
            auto axis = site.turns % 2 ? 2 : 0;
            auto side = box;
            side.max[axis] = box.min[axis] + .55F;
            boxes.push_back(side);
            box.min[axis] = box.max[axis] - .55F;
        }
        boxes.push_back(box);
    }
    terrain_.set_structures(std::move(boxes));
}

void GameWorld::check_building_support()
{
    WorldCollision const collision{continent_, {}, {}, &terrain_};
    if (std::erase_if(construction_.sites, [&](BuildSite const &site) {
            if (support(site.bounds(), collision) >= 9 * continent_.minimum_support())
                return false;
            if (!site.contents.empty()) {
                auto ground =
                    collision.terrain_below(site.position(), std::numeric_limits<float>::max(), 0);
                for (auto item : site.contents)
                    dropped_items_.push_back(
                        {item, {site.x, ground ? ground->height : site.y, site.z}});
            }
            return true;
        }))
        sync_structures();
}

void GameWorld::construct(float dt)
{
    hammer_phases_.clear();
    auto &sites = construction_.sites;
    auto work = [&](BuildSite &site, Character &actor, WorldCollision const &collision) {
        if (site.complete() || !actor.can_act() || !actor.on_ground() || actor.moving() ||
            actor.engaged() || actor.reacting_to_hit() || actor.melee().active() ||
            actor.preparing_attack() || actor.debug_flying() || dialogs_.find(actor) ||
            !site.reachable(actor.eye_position(), collision))
            return;
        // Delivered wood pays for a proportional part of the work. No rounding per tick.
        float const limit = site.work_limit();
        if (site.work >= limit)
            return;
        auto next = std::min(limit, site.work + dt);
        if (next >= site.cost.seconds) {
            for (auto *person : character_roster_)
                if (!person->dead() && site.covers(person->position(), person->collision_body()))
                    return;
            if (campaign_)
                for (auto const &horse : campaign_->horses)
                    if (!horse.dead() && site.covers(horse.position(), Horse::body))
                        return;
        }
        site.work = next;
        hammer_phases_[actor.id().value] = std::fmod(site.work * 2.F, 1.F);
        if (site.complete())
            sync_structures();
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
        if (it == sites.end() || it->party != party.keyid())
            continue;
        auto &site = *it;
        if (!site.reachable(actor.eye_position(), collision)) {
            if (action != BuildAction::None || input.hammer)
                player.feedback.show(ActionResult::Distance);
            continue;
        }
        auto &bag = actor.bag();
        if (action == BuildAction::Remove) {
            auto const spent = static_cast<unsigned>(
                std::ceil(double(site.work) / site.cost.seconds * site.cost.wood));
            if (!site.contents.empty()) {
                player.feedback.show(ActionResult::Busy);
                continue;
            }
            auto const refund = site.delivered - (site.complete() && site.kind == BuildKind::Tent
                                                      ? 0
                                                      : std::min(spent, site.delivered));
            if (refund && !bag.add(game::wood, refund)) {
                player.feedback.show(ActionResult::Capacity);
                continue;
            }
            bool const solid = site.complete();
            sites.erase(it);
            if (solid)
                sync_structures();
            continue;
        }
        if (site.complete() && site.kind == BuildKind::Chest) {
            auto *item = game::find_resource(input.item);
            if (!item)
                continue;
            if (action == BuildAction::Deliver) {
                if (site.contents.size() == BuildSite::chest_capacity)
                    player.feedback.show(ActionResult::Capacity);
                else if (bag.remove(*item, 1))
                    site.contents.push_back(input.item);
                else
                    player.feedback.show(ActionResult::Stock);
            }
            if (action == BuildAction::Take) {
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
        if (action == BuildAction::Deliver && site.delivered < site.cost.wood) {
            auto count =
                std::min(site.cost.wood - site.delivered, bag.quantity_of(game::wood.keyid));
            if (count && bag.remove(game::wood, count))
                site.delivered += count;
            else
                player.feedback.show(ActionResult::Stock);
        }
        if (action == BuildAction::Assign && !site.complete() && party.leader() == actor.id()) {
            if (!site.helpers.empty())
                site.helpers.clear();
            else
                for (auto member : party.members()) {
                    auto &npc = character(member);
                    if (!party.can_command(actor, npc) || !npc.can_act() ||
                        !site.reachable(npc.eye_position(), collision))
                        continue;
                    for (auto &other : sites)
                        std::erase(other.helpers, member.value);
                    party.command(actor, npc, CompanionOrder::Wait);
                    site.helpers.push_back(member.value);
                }
        }
        if (input.hammer && controls.movement == glm::vec2{} && !player.pruning)
            work(site, actor, collision);
    }
    for (auto &site : sites) {
        if (site.helpers.empty())
            continue;
        WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
        std::erase_if(site.helpers, [&](unsigned id) {
            auto &npc = character({id});
            if (npc.dead() || npc.party()->keyid() != site.party ||
                npc.companion_order() != CompanionOrder::Wait || !npc.ai_controller())
                return true;
            work(site, npc, collision);
            return false;
        });
        if (site.complete())
            site.helpers.clear();
    }
}
} // namespace lc1
