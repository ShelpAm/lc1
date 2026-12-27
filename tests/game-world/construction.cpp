#include "game-world/fixture.hpp"
#include "lc1/game/physics/character-motion.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <fstream>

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

BuildSite party_site(WorldSnapshot const &state)
{
    auto const party = state.player(local).party_id;
    check(std::ranges::count(state.sites, party, &BuildSite::party) == 1,
          "the local party has exactly one construction site");
    return *std::ranges::find(state.sites, party, &BuildSite::party);
}

BuildSite &south_wall(std::vector<BuildSite> &sites)
{
    // The fixture's southern curtain crosses (40, -2) between the gatehouse and tower.
    auto const found = std::ranges::find_if(sites, [](BuildSite const &site) {
        auto const box = site.bounds();
        return site.kind == BuildKind::StoneWall && site.town.value() == 1 && box.min.x <= 40 &&
               box.max.x > 40 && box.min.z <= -2 && box.max.z > -2;
    });
    check(found != sites.end(), "the town owns the southern wall beside the gate");
    return *found;
}

BuildSite south_wall(GameWorld const &world)
{
    auto state = capture_world(world);
    return south_wall(state.sites);
}

void damage_south_wall(GameWorld &world, TestSaveSlot const &slot, float amount)
{
    auto saved = world.snapshot();
    auto &wall = south_wall(saved.session.construction.value().sites);
    auto &builder = *std::ranges::find(saved.characters, saved.session.players.front().character,
                                       &SerializedCharacter::keyid);
    builder.x = wall.x;
    builder.z = wall.bounds().max.z + 1;
    wall.damage(amount);
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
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
    auto const initial = party_site(capture_world(world));
    check(initial.work == 0 && bag.quantity_of(game::wood.keyid) == 1,
          "a blueprint reserves space without consuming wood");
    auto id = initial.id;
    build(world, {.action = BuildAction::Deliver, .site = id});
    build(world, {.site = id, .hammer = true});
    advance(world, 4);
    auto working = capture_world(world);
    auto const started = party_site(working);
    check(working.player(local).hammer_phase && started.work > 0 && !started.complete(),
          "holding the hammer advances the site");
    build(world, {});
    advance(world, 6);
    check(party_site(capture_world(world)).work == started.work, "release pauses construction");
    build(world, {.site = id, .hammer = true});
    advance(world, 24);
    auto stopped = party_site(capture_world(world));
    check(!stopped.complete() && !bag.quantity_of(game::wood.keyid),
          "missing timber stalls the job");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(party_site(capture_world(world)).work == stopped.work, "progress survives reload");
    auto &new_bag = world.player(local).bag();
    check(new_bag.add(game::wood, 2), "deliver remainder and store one");
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 15);
    check(party_site(capture_world(world)).complete() && new_bag.quantity_of(game::wood.keyid) == 1,
          "resume spends only missing material");
    build(world, {.action = BuildAction::Deliver, .site = id, .item = game::wood.keyid});
    advance(world, 3);
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(party_site(capture_world(world)).contents == std::vector<unsigned>{game::wood.keyid},
          "chest holds real inventory across a save");
    build(world, {.action = BuildAction::Take, .site = id, .item = game::wood.keyid});
    check(world.player(local).bag().quantity_of(game::wood.keyid) == 1 &&
              party_site(capture_world(world)).contents.empty(),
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
    auto id = party_site(plan).id;
    build(world, {.action = BuildAction::Place, .point = site_position});
    build(world, {.action = BuildAction::Place, .point = {80, 0, 64}});
    check(party_site(capture_world(world)).id == id, "blocked and remote blueprints rejected");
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
    check(party_site(restored).id != id && !hit(restored.terrain),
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
    auto id = party_site(capture_world(world)).id;
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    build(world, {.action = BuildAction::Assign, .site = id});
    advance(world, 16);
    check(party_site(capture_world(world)).complete() &&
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
    check(party_site(state).contents == chest.contents &&
              state.player(local).bag.quantity_of(game::grain.keyid) == 1 &&
              !state.player(local).bag.quantity_of(game::iron.keyid),
          "full chest, full bag and dismantle requests preserve both inventories");
    chest.contents.clear();
    data.session.construction = Construction{2, {chest}};
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    build(world, {.action = BuildAction::Deliver, .site = 1, .item = game::grain.keyid});
    check(world.player(local).bag().quantity_of(game::grain.keyid) == 0, "grain leaves the bag");
    check(
        !world.edit_terrain({site_position, site_position - glm::vec3{0, .65F, 0}, 1, 10}).empty(),
        "remove chest foundation");
    check(!std::ranges::contains(capture_world(world).sites, actor.party, &BuildSite::party) &&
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
    auto id = party_site(capture_world(world)).id;
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 7);
    check(!party_site(capture_world(world)).complete() &&
              WorldCollision{world.continent(), {}, {}, &world.terrain()}.can_stand(
                  actor.position(), .3F, 1.8F),
          "a worker inside the wall footprint cannot be buried on completion");
}

void construction_stone_wall()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.stone_wall = {0, .4F, 2};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &bag = world.player(local).bag();
    check(bag.add(game::wood, 2), "bring wood to a stone wall");
    BuildInput const place{.action = BuildAction::Place,
                           .kind = BuildKind::StoneWall,
                           .turns = 1,
                           .point = {3.5F, 0, 64}};
    build(world, place);
    auto const plan = party_site(capture_world(world));
    check(!plan.town.value() && plan.material_id() == game::stone.keyid,
          "a player builds the same stone wall for their own party");
    build(world, {.action = BuildAction::Deliver, .site = plan.id, .hammer = true});
    check(!party_site(capture_world(world)).delivered && bag.quantity_of(game::wood.keyid) == 2,
          "wood cannot substitute for stone");
    check(bag.add(game::stone, 2), "bring enough stone for the wall");
    build(world, {.action = BuildAction::Deliver, .site = plan.id});
    build(world, {.action = BuildAction::Remove, .site = plan.id});
    check(bag.quantity_of(game::stone.keyid) == 2 && bag.quantity_of(game::wood.keyid) == 2,
          "cancelling a blueprint returns its unused stone");
    build(world, place);
    auto const id = party_site(capture_world(world)).id;
    build(world, {.action = BuildAction::Deliver, .site = id, .hammer = true});
    advance(world, 10);
    auto const built = party_site(capture_world(world));
    check(built.complete() && !built.needs_work() && !bag.quantity_of(game::stone.keyid) &&
              bag.quantity_of(game::wood.keyid) == 2,
          "hammering consumes only the supplied stone");
    WorldCollision collision{world.continent(), {}, {}, &world.terrain()};
    check(collision.segment_blocked({0, 1, 64}, {7, 1, 64}, 0),
          "the completed player wall stops projectiles");
    build(world, {.action = BuildAction::Remove, .site = id});
    check(!WorldCollision{world.continent(), {}, {}, &world.terrain()}.segment_blocked(
              {0, 1, 64}, {7, 1, 64}, 0) &&
              !bag.quantity_of(game::stone.keyid),
          "the owning party can dismantle its wall without reclaiming spent material");
}

void construction_city_migration()
{
    TestSaveSlot slot;
    // The old format had no town, wall initialization, durability or stone fields.
    std::ofstream{slot.directory() / "session.yaml"} << R"(players: [{keyid: 1, character: 1}]
example: 0
construction:
  next_id: 8
  sites:
    - id: 7
      party: 1
      kind: Wall
      x: 1.55
      y: 0
      z: 64
      turns: 1
      cost: {wood: 2, seconds: 1}
      delivered: 1
      work: 0.5
      contents: []
      helpers: []
)";
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const old = party_site(capture_world(world));
    check(old.id == 7 && old.work == .5F && old.delivered == 1 &&
              old.material_id() == game::wood.keyid,
          "migration preserves the existing party site and its progress");
    auto const wall = south_wall(world);
    check(!wall.party && wall.complete() && !wall.needs_work() && wall.id >= 8,
          "migration adds a finished town wall without reusing a construction id");
    WorldCollision collision{world.continent(), {}, {}, &world.terrain()};
    check(collision.segment_blocked({wall.x, 1, 1}, {wall.x, 1, -5}, 0) &&
              !collision.segment_blocked({0, 1, 1}, {0, 1, -5}, 0),
          "the city gate stays open beside the migrated wall");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const restored = capture_world(world);
    check(party_site(restored).id == old.id && south_wall(world).id == wall.id &&
              std::ranges::count(restored.sites, wall.position(), &BuildSite::position) == 1,
          "reloading preserves the original wall id without duplicating the segment");
}

void construction_city_repair()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.stone_wall = {0, 1, 2};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto const intact = south_wall(world);
    damage_south_wall(world, slot, 50);
    build(world, {.action = BuildAction::Remove, .site = intact.id});
    build(world, {.site = intact.id, .hammer = true});
    advance(world, 12);
    auto const damaged = south_wall(world);
    check(damaged.id == intact.id && damaged.durability.value() == 50 &&
              damaged.work == intact.work && damaged.complete(),
          "a visiting party cannot dismantle a town wall or repair it without stone");
    check(WorldCollision{world.continent(), {}, {}, &world.terrain()}.segment_blocked(
              {intact.x, 1, 1}, {intact.x, 1, -5}, 0),
          "partial damage leaves the finished wall solid");
    check(world.player(local).bag().add(game::stone, 2), "supply stone for repairs");
    build(world, {.action = BuildAction::Deliver, .site = intact.id, .hammer = true});
    auto const midway = south_wall(world);
    check(midway.durability.value() > 50 && midway.durability.value() < 100 &&
              world.player(local).bag().quantity_of(game::stone.keyid) == 1,
          "repairing half of a two-stone wall uses one stone and takes time");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(south_wall(world).durability.value() == midway.durability.value(),
          "partial repairs persist across a save");
    build(world, {.site = intact.id, .hammer = true});
    advance(world, 20);
    auto const restored = south_wall(world);
    check(restored.durability.value() == 100 && restored.work == intact.work && !restored.party &&
              world.player(local).bag().quantity_of(game::stone.keyid) == 1,
          "repairs resume with paid material without transferring ownership");
}

void construction_city_breach()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.stone_wall = {0, .4F, 2};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto const intact = south_wall(world);
    auto const before = world.terrain();
    damage_south_wall(world, slot, 100);
    auto const gap = south_wall(world);
    check(gap.id == intact.id && !gap.complete() && !gap.delivered && !gap.work &&
              gap.durability.value() == 0,
          "a breach leaves the same town blueprint with no prepaid materials");
    auto const x = intact.x;
    auto const neighbour = intact.bounds().max.x + 1;
    WorldCollision open{world.continent(), {}, {}, &world.terrain()};
    check(!open.segment_blocked({x, 1, 1}, {x, 1, -5}, 0) &&
              open.move({x, 0, 1}, {0, -6}, .3F, 1.8F).z < -4 &&
              open.segment_blocked({neighbour, 1, 1}, {neighbour, 1, -5}, 0),
          "only the breached bay opens to walkers and arrows, with no static wall behind it");
    WorldCollision closed{world.continent(), {}, {}, &before};
    auto const merlons = intact.merlons();
    check(!merlons.empty(), "the stone wall includes battlements");
    for (auto const &merlon : merlons) {
        auto const center = (merlon.min + merlon.max) * .5F;
        glm::vec3 const from{center.x, center.y, 1}, to{center.x, center.y, -5};
        check(closed.segment_blocked(from, to, 0) && !open.segment_blocked(from, to, 0),
              "the breach removes the merlons along with the curtain");
    }
    build(world, {.action = BuildAction::Remove, .site = intact.id});
    check(world.player(local).bag().add(game::stone, 2), "supply replacement stone");
    build(world, {.action = BuildAction::Deliver, .site = intact.id, .hammer = true});
    advance(world, 10);
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const rebuilt = south_wall(world);
    check(rebuilt.id == intact.id && rebuilt.complete() && rebuilt.durability.value() == 100 &&
              !world.player(local).bag().quantity_of(game::stone.keyid) &&
              WorldCollision{world.continent(), {}, {}, &world.terrain()}.segment_blocked(
                  {x, 1, 1}, {x, 1, -5}, 0),
          "rebuilding the protected town blueprint closes the breach after reload");
}

void construction_city_foundation()
{
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const wall = south_wall(world);
    auto const box = wall.bounds();
    check(
        !world.edit_terrain({{box.min.x + .5F, 0, wall.z}, {box.max.x - .5F, 0, wall.z}, 2.5F, 10})
             .empty(),
        "excavate the ground beneath one city wall segment");
    auto const collapsed = south_wall(world);
    check(collapsed.id == wall.id && !collapsed.complete() && !collapsed.durability.value(),
          "foundation failure leaves a town blueprint for reconstruction");
    auto const neighbour = box.max.x + 1;
    WorldCollision after{world.continent(), {}, {}, &world.terrain()};
    check(!after.segment_blocked({wall.x, 1, 1}, {wall.x, 1, -5}, 0) &&
              after.segment_blocked({neighbour, 1, 1}, {neighbour, 1, -5}, 0),
          "the unsupported curtain falls but the adjacent wall remains solid");
}

void construction_defense_storage()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto const &actor = *std::ranges::find(data.characters, data.session.players.front().character,
                                           &SerializedCharacter::keyid);
    BuildSite armory{1, 0, BuildKind::Armory, 4.5F, 0, 64, 0, {0, 1, 1}, 1, 1};
    armory.town = 1;
    BuildSite granary{2, actor.party, BuildKind::Granary, -4.5F, 0, 64, 0, {0, 1, 1}, 1, 1};
    data.session.construction = Construction{3, {armory, granary}, true, true};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &bag = world.player(local).bag();
    check(bag.add(game::grain, 1) && bag.add(game::arrow, 1), "supply both stores");
    auto store = [&](BuildSite const &site, BuildAction action, unsigned item) {
        build(world, {.action = action, .site = site.id, .item = item}, 0);
    };
    store(armory, BuildAction::Deliver, game::grain.keyid);
    store(granary, BuildAction::Deliver, game::arrow.keyid);
    check(bag.quantity_of(game::grain.keyid) && bag.quantity_of(game::arrow.keyid),
          "the armory rejects food and the granary rejects ammunition");
    store(armory, BuildAction::Deliver, game::arrow.keyid);
    store(granary, BuildAction::Deliver, game::grain.keyid);
    check(!bag.quantity_of(game::grain.keyid) && !bag.quantity_of(game::arrow.keyid),
          "the party can donate arrows and put away its own grain");
    store(armory, BuildAction::Take, game::arrow.keyid);
    store(granary, BuildAction::Take, game::grain.keyid);
    auto const state = capture_world(world);
    auto const saved = std::ranges::find(state.sites, armory.id, &BuildSite::id);
    check(saved != state.sites.end() && saved->contents == std::vector{game::arrow.keyid} &&
              !bag.quantity_of(game::arrow.keyid) && bag.quantity_of(game::grain.keyid),
          "only the party's own stock can be withdrawn");
}

void construction_defense_geometry()
{
    auto const map = Continent::make_present(fixtures);
    Construction yard;
    auto add = [&](BuildKind kind, float x) {
        yard.sites.push_back({yard.next_id++, 1, kind, x, 0, 56, 0, {1, 1}, 1, 1});
    };
    add(BuildKind::Barricade, -16);
    add(BuildKind::TrainingGround, -8);
    add(BuildKind::WatchPost, 0);
    add(BuildKind::Stable, 8);
    add(BuildKind::Gate, 24);
    Terrain terrain;
    terrain.set_structures(yard.collision_boxes());
    WorldCollision closed{map, {}, {}, &terrain};
    check(closed.segment_blocked({24, 1, 59}, {24, 1, 53}, 0) &&
              closed.move({-16, 0, 59}, {0, -6}, .3F, 1.8F).z > 56,
          "a lowered gate blocks arrows and barricades stop entry");
    for (float x : {-8.F, 0.F, 8.F})
        check(closed.move({x, 0, 60}, {0, -4}, .3F, 1.8F).z < 56.1F,
              "troops can enter the training ground, watch post and stable");
    auto &gate = yard.sites.back();
    gate.open = true;
    terrain.set_structures(yard.collision_boxes());
    WorldCollision open{map, {}, {}, &terrain};
    check(!open.segment_blocked({24, 1, 59}, {24, 1, 53}, 0) &&
              open.segment_blocked({30.5F, 1, 59}, {30.5F, 1, 53}, 0) &&
              open.segment_blocked({24, 7, 59}, {24, 7, 53}, 0) && gate.covers({24, 0, 56}, {}),
          "a raised gate retains its jambs, lintel and closing clearance check");
}

void construction_wall_access()
{
    auto const map = Continent::make_present(fixtures);
    Construction wall{4,
                      {{1, 1, BuildKind::WallStairs, 0, 0, 55, 0, {0, 1, 1}, 1, 1},
                       {2, 1, BuildKind::StoneWall, 0, 0, 45, 2, {0, 1, 1}, 1, 1},
                       {3, 1, BuildKind::ArrowTower, 10, 0, 45, 0, {0, 1, 1}, 1, 1}}};
    Terrain terrain;
    terrain.set_structures(wall.collision_boxes());
    WorldCollision collision{map, {}, {}, &terrain};
    CharacterBody const body;
    glm::vec3 feet{0, 0, 64};
    CharacterMotion motion{collision, body, feet};
    motion.update(9, collision, body, feet, {0, 0, -2});
    check(motion.on_ground() && feet.y == 8 && feet.z < 47,
          "ordinary steps lead from the ground onto the wall");
    motion.update(5, collision, body, feet, {2, 0, 0});
    check(motion.on_ground() && feet.y == 8 && feet.x > 9 &&
              !collision.segment_blocked(feet + glm::vec3{0, body.eye_height, 0}, {10, 9, 35}, 0),
          "the inner walk reaches the tower with enough headroom and a clear shot");
}

void construction_ditch()
{
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.construction.ditch = {1, .2F};
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    check(world.player(local).bag().add(game::wood, 1), "bring ditch materials");
    constexpr glm::vec3 center{3.5F, 0, 64};
    build(world,
          {.action = BuildAction::Place, .kind = BuildKind::Ditch, .turns = 1, .point = center});
    auto const plan = party_site(capture_world(world));
    build(world, {.action = BuildAction::Deliver, .site = plan.id, .hammer = true});
    advance(world, 8);
    check(party_site(capture_world(world)).complete(), "excavation completes");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    WorldCollision collision{world.continent(), {}, {}, &world.terrain()};
    for (float z : {61.F, 64.F, 67.F}) {
        auto const ground = collision.terrain_below({center.x, 1, z}, 4, 0);
        check(ground && ground->height < -.5F &&
                  !collision.segment_blocked({center.x, 2, z}, {center.x, -.4F, z}, 0),
              "a rotated ditch leaves a real excavation with no blocking box after reload");
    }
}

void construction_defense_migration()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto const map = Continent::make_present(fixtures);
    auto &legacy = data.session.construction.value();
    legacy.seed_walls(map, {0, 1, 1});
    auto const west = std::ranges::find(legacy.sites, -70.F, &BuildSite::x);
    check(west != legacy.sites.end(), "fixture has a western wall");
    west->turns = 1;
    west->damage(25);
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto saved = world.snapshot();
    auto &sites = saved.session.construction.value().sites;
    auto const migrated = std::ranges::find(sites, west->id, &BuildSite::id);
    check(migrated != sites.end() && migrated->durability.value() == 75 &&
              std::ranges::all_of(migrated->merlons(),
                                  [&](auto const &box) { return box.max.x < west->x; }),
          "old western merlons move outside without replacing the damaged wall");
    auto const gate = std::ranges::find(sites, BuildKind::Gate, &BuildSite::kind);
    check(gate != sites.end() && gate->open.value() && gate->town.value() == 1,
          "the southern gate starts open");
    gate->open = false;
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
    auto const state = capture_world(world);
    check(std::ranges::count(state.sites, gate->position(), &BuildSite::position) == 1 &&
              WorldCollision{map, {}, {}, &state.terrain}.segment_blocked({0, 1, 1}, {0, 1, -5}, 0),
          "reloading does not duplicate or reopen the town gate");
}

void construction_guard_assignment()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    BuildSite gate{1, 1, BuildKind::Gate, 0, 0, 60, 0, {1, 1}, 1, 1};
    gate.open = true;
    data.session.construction = Construction{2, {gate}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &leader = world.player(local);
    constexpr CharacterId soldier{100025};
    auto &recruit = world.character(soldier);
    leader.party()->recruit(leader, recruit);
    auto const start = recruit.position();
    BuildInput const assign{.action = BuildAction::Assign, .site = gate.id};
    build(world, assign);
    advance(world, 60);
    auto const posted = party_site(capture_world(world));
    check(std::ranges::contains(posted.guards.value(), soldier.value) &&
              recruit.companion_order() == CompanionOrder::Wait &&
              glm::distance(recruit.position(), start) > 1,
          "assigning a follower to a finished gate sends them to its guard post");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(std::ranges::contains(party_site(capture_world(world)).guards.value(), soldier.value),
          "the gate retains its assigned guard across reload");
    build(world, assign);
    check(!std::ranges::contains(party_site(capture_world(world)).guards.value(), soldier.value) &&
              world.character(soldier).companion_order() == CompanionOrder::Follow,
          "assigning again recalls the posted soldier into the party");
}

void construction_guard_rebuild()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    BuildSite const post{1, 1, BuildKind::WatchPost, 4, 0, 64, 0, {1, 1}, 1, 1};
    BuildSite const armory{2, 1, BuildKind::Armory, -4, 0, 64, 0, {0, 1, 1}, 1, 1};
    BuildSite wall{3, 1, BuildKind::StoneWall, 0, 0, 58, 0, {0, .4F, 2}, 2, .4F};
    wall.damage(100);
    data.session.construction = Construction{4, {post, armory, wall}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &leader = world.player(local);
    leader.party()->recruit(leader, world.character({100025}));
    check(leader.bag().add(game::stone, 3), "the player carries replacement stone");
    auto site = [&](unsigned id) {
        auto const snapshot = capture_world(world);
        auto const it = std::ranges::find(snapshot.sites, id, &BuildSite::id);
        check(it != snapshot.sites.end(), "the military site retains its identity");
        return *it;
    };
    build(world, {.action = BuildAction::Assign, .site = post.id});
    advance(world, 40);
    auto const empty = site(wall.id);
    check(!empty.delivered && !empty.work && leader.bag().quantity_of(game::stone.keyid) == 3,
          "an empty armory cannot rebuild a breach or take stone from the leader's bag");
    BuildInput const donate{
        .action = BuildAction::Deliver, .site = armory.id, .item = game::stone.keyid};
    build(world, donate);
    advance(world, 120);
    auto const partial = site(wall.id);
    check(site(armory.id).contents.empty() && partial.delivered == 1 && partial.work > 0 &&
              !partial.complete(),
          "the stationed guard uses the only available stone and stops at partial progress");
    build(world, donate);
    advance(world, 120);
    auto const rebuilt = site(wall.id);
    check(site(armory.id).contents.empty() && leader.bag().quantity_of(game::stone.keyid) == 1 &&
              rebuilt.complete() && rebuilt.durability.value() == 100 &&
              WorldCollision{world.continent(), {}, {}, &world.terrain()}.segment_blocked(
                  {0, 1, 61}, {0, 1, 55}, 0),
          "restocking the armory lets the guard finish reconstruction and seal the breach");
}
} // namespace tests
