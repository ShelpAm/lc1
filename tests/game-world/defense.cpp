#include "game-world/fixture.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace tests {
namespace {
using namespace lc1;
constexpr CharacterId sentry{100025};

BuildSite town_site(unsigned id, BuildKind kind, float x, float z)
{
    auto const cost = ConstructionSettings{}.cost(kind);
    return {.id = id,
            .party = 0,
            .kind = kind,
            .x = x,
            .y = 0,
            .z = z,
            .turns = 0,
            .cost = cost,
            .delivered = cost.quantity(),
            .work = cost.seconds,
            .town = 1,
            .open = kind == BuildKind::Gate};
}

void prepare_watch(SerializedWorld &data)
{
    data.session.example = 0;
    auto &guard = *std::ranges::find(data.characters, sentry.value, &SerializedCharacter::keyid);
    guard.x = -8;
    guard.z = 66;
    data.session.relations.value().guards = {sentry.value};
    auto post = town_site(1, BuildKind::WatchPost, guard.x, guard.z);
    post.guards = std::vector{sentry.value};
    data.session.construction = Construction{
        6,
        {post, town_site(2, BuildKind::Gate, 13, 60), town_site(3, BuildKind::Beacon, 5, 65),
         town_site(4, BuildKind::Bell, -4, 61), town_site(5, BuildKind::StoneWall, 0, 61)},
        true,
        true};
}

void mine(GameWorld &world)
{
    update_world(
        world, 0,
        {.player_intent = {.swing_weapon = true, .attack_direction = AttackDirection::Thrust}});
    for (int i = 0; i < 55; ++i)
        update_world(world, .02F, {});
}
} // namespace

void defense_warning()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    prepare_watch(data);
    data.weapons.push_back({.keyid = game::pickaxe.keyid,
                            .attack = 30,
                            .range = 1.4F,
                            .model = {},
                            .action = WeaponAction::MineOre});
    data.characters.front().main_hand = game::pickaxe.keyid;
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.attack_cooldown_seconds = .6F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    mine(world);
    auto first = capture_world(world);
    check(first.defenses.size() == 1 && first.defenses.front().phase == DefensePhase::Investigate &&
              first.defenses.front().warned && first.defenses.front().suspect == 1 &&
              first.sites[1].open.value() && !first.sites[2].lit.value() &&
              world.relations().crimes.empty(),
          "a witnessed first blow warns the offender without closing the gate or filing a charge");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    mine(world);
    auto alarm = capture_world(world);
    check(alarm.defenses.front().phase == DefensePhase::Alarm && !alarm.sites[1].open.value() &&
              alarm.sites[2].lit.value() && alarm.sites[3].lit.value() &&
              world.is_hostile(world.character(sentry), world.player(PlayerId{1})) &&
              world.relations().wanted(1, world.character(sentry).party()->faction()),
          "continued vandalism after reloading escalates to pursuit, signals and a closed gate");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const saved = capture_world(world);
    check(saved.sites[3].lit.value() && saved.defenses.front().phase == DefensePhase::Alarm &&
              WorldCollision{world.continent(), {}, {}, &world.terrain()}.segment_blocked(
                  {13, 1, 59}, {13, 1, 61}, 0),
          "loading a lockdown restores both alarms and the physical gate before the first tick");
}

void defense_hearing()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    prepare_watch(data);
    data.weapons.push_back({.keyid = game::pickaxe.keyid,
                            .attack = 20,
                            .range = 1.4F,
                            .model = {},
                            .action = WeaponAction::MineOre});
    data.characters.front().main_hand = game::pickaxe.keyid;
    auto &build = data.session.construction.value();
    build.sites.push_back(town_site(build.next_id++, BuildKind::Armory, -4, 66));
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    mine(world);
    auto const heard = capture_world(world);
    check(!heard.defenses.empty() && heard.defenses.front().phase == DefensePhase::Investigate &&
              !heard.defenses.front().warned && world.relations().crimes.empty(),
          "a noise behind an obstruction sends a guard to investigate without identifying an "
          "offender");
}

void defense_retreat()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    prepare_watch(data);
    auto &build = data.session.construction.value();
    build.sites.back().damage(100);
    build.sites.push_back(town_site(build.next_id++, BuildKind::Keep, -8, 84));
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.02F, {});
    auto gap = capture_world(world);
    check(!gap.defenses.empty() && gap.defenses.front().phase == DefensePhase::Breach &&
              !gap.sites[1].open.value(),
          "guards discover a collapsed segment and seal the gate");
    build.sites[1].damage(100);
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    auto const keep = build.sites.back();
    for (int i = 0; i < 450; ++i)
        world.update(.04F, {});
    check(capture_world(world).defenses.front().phase == DefensePhase::Retreat &&
              glm::distance(world.character(sentry).position(), keep.position()) < 8,
          "a second lost approach draws a real defender back toward the keep");
}

void defense_manual_alarm()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    prepare_watch(data);
    auto &bell = data.session.construction.value().sites[3];
    bell.x = 0;
    bell.z = 66;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.01F, {{PlayerId{1},
                         {.build = BuildInput{.action = BuildAction::Operate, .site = bell.id}}}});
    world.update(.05F, {});
    auto state = capture_world(world);
    check(!state.sites[1].open.value() && state.sites[2].lit.value() &&
              state.sites[3].lit.value() && world.relations().crimes.empty(),
          "a manual bell warns the garrison without accusing a bystander");
    for (int i = 0; i < 400; ++i)
        world.update(.1F, {});
    auto quiet = capture_world(world);
    check(quiet.sites[1].open.value() && !quiet.sites[2].lit.value() && !quiet.sites[3].lit.value(),
          "an all clear opens the gate and extinguishes the signal");
}

void defense_drill()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &guard = *std::ranges::find(data.characters, sentry.value, &SerializedCharacter::keyid);
    guard.main_hand = game::bow.keyid;
    guard.archery = 12;
    auto yard = town_site(1, BuildKind::TrainingGround, guard.x, guard.z);
    yard.guards = std::vector{sentry.value};
    auto granary = town_site(2, BuildKind::Granary, 8, 57);
    granary.contents = {game::meal.keyid};
    data.session.construction = Construction{3, {yard, granary}, true, true};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.05F, {});
    auto const first = world.character(sentry).archery().skill();
    check(first > guard.archery.value() && capture_world(world).sites.back().contents.empty(),
          "a posted archer can train with a meal from the town granary");
    for (int i = 0; i < 400; ++i)
        world.update(.1F, {});
    check(world.character(sentry).archery().skill() == first,
          "training pauses when rations run out");
}

void defense_stable()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.campaign = Campaign{.hour = 10,
                                     .markets = {},
                                     .camps = {},
                                     .reports = {},
                                     .wounded = {},
                                     .horses = {{.keyid = 77,
                                                 .owner = 1,
                                                 .rider = 0,
                                                 .x = -5,
                                                 .y = 0,
                                                 .z = 64,
                                                 .yaw = 0,
                                                 .health = Health{25}}}};
    auto granary = town_site(2, BuildKind::Granary, 8, 57);
    granary.contents = {game::grain.keyid};
    data.session.construction =
        Construction{3, {town_site(1, BuildKind::Stable, -5, 64), granary}, true, true};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const before = world.campaign()->horse_for(1)->hp();
    world.update(.1F, {});
    auto const after = world.campaign()->horse_for(1)->hp();
    check(after > before && capture_world(world).sites.back().contents.empty(),
          "an injured dismounted horse inside a stable receives feed and recovers");
    for (int i = 0; i < 400; ++i)
        world.update(.1F, {});
    check(world.campaign()->horse_for(1)->hp() == after, "an empty store cannot heal a horse");
}

void defense_tower_access()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &guard = *std::ranges::find(data.characters, sentry.value, &SerializedCharacter::keyid);
    guard.z = 64;
    guard.main_hand = game::bow.keyid;
    data.characters.front().x = -6;
    auto tower = town_site(1, BuildKind::ArrowTower, 10, 45);
    tower.guards = std::vector{sentry.value};
    data.session.construction = Construction{4,
                                             {tower, town_site(2, BuildKind::WallStairs, 0, 55),
                                              town_site(3, BuildKind::StoneWall, 0, 45)},
                                             true,
                                             true};
    data.session.construction.value().sites.back().turns = 2;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    for (int i = 0; i < 640; ++i)
        world.update(.05F, {});
    auto const p = world.character(sentry).position();
    check(p.y >= 8 && p.x > 5 && p.x < 15 && p.z > 40 && p.z < 50,
          "an archer climbs the stair, crosses the wall and reaches the tower");
}

void defense_gate_clearance()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    prepare_watch(data);
    auto &build = data.session.construction.value();
    auto &gate = build.sites[1];
    gate.x = 0;
    gate.z = 64;
    build.defenses.value().push_back({.town = 1, .phase = DefensePhase::Alarm, .remaining = 15});
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.01F, {});
    check(capture_world(world).sites[1].open.value(),
          "the alarm must not close the gate on a person");
    for (int i = 0; i < 20; ++i)
        update_world(world, .05F, {.player_intent = {.move = {0, 1}}});
    check(!capture_world(world).sites[1].open.value(),
          "the garrison lowers the gate once the person clears the opening");
    data.characters.front().z = 66;
    data.session.campaign = Campaign{
        .hour = 10,
        .markets = {},
        .camps = {},
        .reports = {},
        .wounded = {},
        .horses = {{.keyid = 77, .owner = 1, .rider = 0, .x = 0, .y = 0, .z = 64, .yaw = 0}}};
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    world.update(.1F, {});
    check(capture_world(world).sites[1].open.value(),
          "a riderless horse also obstructs the portcullis");
}

void defense_tower_withdrawal()
{
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &guard = *std::ranges::find(data.characters, sentry.value, &SerializedCharacter::keyid);
    guard.x = 10;
    guard.y = 8;
    guard.z = 45;
    guard.main_hand = game::bow.keyid;
    data.characters.front().x = -10;
    auto tower = town_site(1, BuildKind::ArrowTower, 10, 45);
    tower.guards = std::vector{sentry.value};
    auto wall = town_site(3, BuildKind::StoneWall, 0, 45);
    wall.turns = 2;
    auto gap = town_site(4, BuildKind::StoneWall, -10, 45);
    auto gate = town_site(5, BuildKind::Gate, -20, 45);
    gap.damage(100);
    gate.damage(100);
    auto keep = town_site(6, BuildKind::Keep, 0, 77);
    keep.turns = 2;
    data.session.construction = Construction{
        7, {tower, town_site(2, BuildKind::WallStairs, 0, 55), wall, gap, gate, keep}, true, true};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &archer = world.character(sentry);
    auto const health = archer.health().current();
    for (int i = 0; i < 660; ++i) {
        world.update(.04F, {});
        if (archer.position().y > .5F && archer.position().y < 7)
            check(std::abs(archer.position().x) < 2.2F && archer.position().z >= 47,
                  "the withdrawing archer descends the stair instead of jumping off the tower");
    }
    check(archer.health().current() == health &&
              glm::distance(archer.position(), keep.position()) < 8,
          "the tower guard reaches the keep uninjured");
}
} // namespace tests
