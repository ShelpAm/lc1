#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace tests {
namespace {
using namespace lc1;
constexpr PlayerId local{1};
constexpr glm::vec3 site_position{1.55F, 0, 64};

void build(GameWorld &world, BuildInput input, float dt = .05F)
{
    world.update(dt, {{local, {.build = input}}});
}

void advance(GameWorld &world, int ticks)
{
    for (int i = 0; i < ticks; ++i)
        world.update(.05F, {});
}
} // namespace

void construction_resume()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.chest = {2, 1};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &bag = world.player(local).bag();
    check(bag.add(game::wood, 1), "supply a plank");
    build(world, {.action = BuildAction::Place, .point = site_position});
    auto initial = capture_world(world);
    check(initial.sites.size() == 1 && initial.sites.front().work == 0 &&
              bag.quantity_of(game::wood.keyid) == 1,
          "a blueprint reserves space without consuming wood");
    auto id = initial.sites.front().id;
    build(world, {.action = BuildAction::Deliver, .site = id});
    build(world, {.site = id, .hammer = true});
    advance(world, 4);
    auto working = capture_world(world);
    check(working.player(local).hammer_phase && working.sites.front().work > 0 &&
              !working.sites.front().complete(),
          "holding the hammer advances the site");
    build(world, {});
    advance(world, 6);
    check(capture_world(world).sites.front().work == working.sites.front().work,
          "release pauses construction");
    build(world, {.site = id, .hammer = true});
    advance(world, 24);
    auto stopped = capture_world(world).sites.front();
    check(!stopped.complete() && !bag.quantity_of(game::wood.keyid),
          "missing timber stalls the job");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(capture_world(world).sites.front().work == stopped.work, "progress survives reload");
    auto &new_bag = world.player(local).bag();
    check(new_bag.add(game::wood, 2), "deliver remainder and store one");
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 15);
    check(capture_world(world).sites.front().complete() &&
              new_bag.quantity_of(game::wood.keyid) == 1,
          "resume spends only missing material");
    build(world, {.action = BuildAction::Deliver, .site = id, .item = game::wood.keyid});
    advance(world, 3);
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(capture_world(world).sites.front().contents == std::vector<unsigned>{game::wood.keyid},
          "chest holds real inventory across a save");
    build(world, {.action = BuildAction::Take, .site = id, .item = game::wood.keyid});
    check(world.player(local).bag().quantity_of(game::wood.keyid) == 1 &&
              capture_world(world).sites.front().contents.empty(),
          "one item returned");
}

void construction_collision()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.wall = {1, .2F};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    world.player(local).bag().add(game::wood, 1);
    build(world, {.action = BuildAction::Place,
                  .kind = BuildKind::Wall,
                  .turns = 1,
                  .point = site_position});
    auto plan = capture_world(world);
    check(!plan.sites.empty(), "wall blueprint on clear land");
    auto id = plan.sites.front().id;
    build(world, {.action = BuildAction::Place, .point = site_position});
    build(world, {.action = BuildAction::Place, .point = {80, 0, 64}});
    check(capture_world(world).sites.size() == 1, "blocked and remote blueprints rejected");
    auto hit = [&](Terrain const &terrain) {
        WorldCollision c{world.continent(), {}, {}, &terrain};
        return c.segment_blocked({0, 1, 64}, {3, 1, 64}, .01F);
    };
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 8);
    auto solid = capture_world(world);
    check(!hit(plan.terrain) && hit(solid.terrain), "only finished wall blocks projectiles");
    auto end = WorldCollision{world.continent(), {}, {}, &world.terrain()}.move({0, 0, 64}, {3, 0},
                                                                                .3F, 1.8F);
    check(end.x < site_position.x, "wall blocks walking");
    build(world, {.action = BuildAction::Remove, .site = id});
    check(!hit(world.terrain()) && hit(solid.terrain),
          "removal opens path and preserves older snapshot");
    build(world, {.action = BuildAction::Place, .point = site_position});
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto restored = capture_world(world);
    check(restored.sites.size() == 1 && restored.sites.front().id != id && !hit(restored.terrain),
          "removed wall stays gone and cannot alias a new site");
}

void construction_helpers()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.campfire = {1, .5F};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &player = world.player(local);
    auto &npc = world.character({100025});
    player.party()->recruit(player, npc);
    player.bag().add(game::wood, 1);
    build(world,
          {.action = BuildAction::Place, .kind = BuildKind::Campfire, .point = {1.3F, 0, 63}});
    auto plan = capture_world(world);
    check(!plan.sites.empty(), "campfire blueprint placed");
    auto id = plan.sites.front().id;
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    build(world, {.action = BuildAction::Assign, .site = id});
    advance(world, 16);
    check(capture_world(world).sites.front().complete() &&
              !player.bag().quantity_of(game::wood.keyid),
          "companion finishes with delivered supplies while player stops");
}

void construction_storage()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &actor = *std::ranges::find(data.characters, data.session.players.front().character,
                                     &SerializedCharacter::keyid);
    actor.bag_capacity = game::grain.weight;
    actor.bag = {{game::grain.keyid, 1}};
    BuildSite chest{1, actor.party, BuildKind::Chest, 1.55F, 0, 64, 0, {1, 1}, 1, 1};
    chest.contents.assign(BuildSite::chest_capacity, game::iron.keyid);
    data.session.construction = Construction{2, {chest}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    build(world, {.action = BuildAction::Deliver, .site = 1, .item = game::grain.keyid});
    build(world, {.action = BuildAction::Take, .site = 1, .item = game::iron.keyid});
    build(world, {.action = BuildAction::Remove, .site = 1});
    auto state = capture_world(world);
    check(state.sites.size() == 1 && state.sites.front().contents == chest.contents &&
              state.player(local).bag.quantity_of(game::grain.keyid) == 1 &&
              !state.player(local).bag.quantity_of(game::iron.keyid),
          "full chest, full bag and dismantle requests preserve both inventories");
    auto &record = data.session.construction.value().sites.front();
    record.contents.clear();
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    build(world, {.action = BuildAction::Deliver, .site = 1, .item = game::grain.keyid});
    check(world.player(local).bag().quantity_of(game::grain.keyid) == 0, "grain leaves the bag");
    check(
        !world.edit_terrain({site_position, site_position - glm::vec3{0, .65F, 0}, 1, 10}).empty(),
        "remove chest foundation");
    check(capture_world(world).sites.empty() &&
              std::ranges::count(world.dropped_items(), game::grain.keyid,
                                 &DroppedItem::resource) == 1,
          "collapse releases the stored item once");
}

void construction_foundation()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto const &actor = *std::ranges::find(data.characters, data.session.players.front().character,
                                           &SerializedCharacter::keyid);
    data.session.construction =
        Construction{3,
                     {{1, actor.party, BuildKind::Wall, 1.55F, 0, 64, 1, {1, 1}, 1, 1},
                      {2, actor.party, BuildKind::Wall, 1.55F, 0, 66, 1, {1, 1}, 1, 1}}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    check(!world.edit_terrain({{1.55F, 0, 63.25F}, {1.55F, -.45F, 64.75F}, .64F, 10}).empty(),
          "cut under narrow wall");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    WorldCollision after{world.continent(), {}, {}, &world.terrain()};
    check(!after.segment_blocked({0, 1, 64}, {3, 1, 64}, 0) &&
              after.segment_blocked({0, 1, 66}, {3, 1, 66}, 0),
          "digging under one thin wall leaves the supported neighbour standing after reload");
}

void construction_occupied()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.wall = {1, .15F};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &actor = world.player(local);
    actor.bag().add(game::wood, 1);
    build(world,
          {.action = BuildAction::Place, .kind = BuildKind::Wall, .point = actor.position()});
    auto state = capture_world(world);
    check(!state.sites.empty(), "unbuilt markers allow standing inside the footprint");
    auto id = state.sites.front().id;
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 7);
    check(!capture_world(world).sites.front().complete() &&
              WorldCollision{world.continent(), {}, {}, &world.terrain()}.can_stand(
                  actor.position(), .3F, 1.8F),
          "a worker inside the wall footprint cannot be buried on completion");
}
} // namespace tests
