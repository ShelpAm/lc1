#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <chrono>
#include <iostream>

namespace tests {
void bandit_archery()
{
    using namespace lc1;
    TestSaveSlot slot{1004};
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1)
            c.bag = {{game::arrow.keyid, 3}};
        else if (c.keyid == 100025) {
            c.courage = 1;
            c.main_hand = 1001;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
        else
            c.x += 40;
    }

    struct Encounter {
        float distance, radius;
        bool cover;
    };

    for (auto [distance, radius, cover] :
         {Encounter{20, 24, false}, Encounter{10, 6, false}, Encounter{10, 6, true}}) {
        float const camp = 64.F - distance;
        gang.raid_zone = RaidZone{-30, camp, radius};
        std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid)->x = -30;
        std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid)->x = -30;
        std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid)->z = camp;
        Save::write(slot.directory(), data);
        // A wall beside the firing lane lets the archer break sight after the hit.
        std::vector<ContinentBlock> blocks;
        if (cover)
            blocks.push_back({{-28.6F, 0, 27.F}, {-28.4F, 3, 31.F}});
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, blocks};
        auto &bandit = world.character(CharacterId{100025});
        auto &player = world.player(PlayerId{1});
        update_world(world, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
        check(!bandit.moving(), "an unprovoked bandit respects camp and perception limits");
        update_world(world, .01F,
                     {.player_intent = {.release_attack = true,
                                        .point_direction = {0, distance > 16 ? .05F : 0.F, -1}}});
        for (int i = 0; i < 50; ++i)
            world.update(.05F, {});
        check(bandit.hit_sequence() == 1 && world.is_hostile(bandit, player) &&
                  bandit.position().z > camp,
              "the wounded bandit pursues a distant or out-of-zone shooter");
        if (cover) {
            player.move(world.continent(), {4, 0, 0});
            auto const start = bandit.position().z;
            for (int i = 0; i < 45; ++i)
                world.update(.05F, {});
            check(bandit.position().z < start && !player.hit_sequence(),
                  "breaking sight ends the chase and sends the bandit home");
        }
        else if (distance > radius) {
            for (int i = 0; i < 110 && !player.hit_sequence(); ++i)
                world.update(.05F, {});
            check(player.hit_sequence() && !gang.raid_zone.value()->contains(bandit.position()),
                  "the bandit leaves camp to hit the shooter");
            for (int i = 0; i < 250; ++i)
                world.update(.05F, {});
            check(gang.raid_zone.value()->contains(bandit.position()),
                  "the pursuit times out even with the shooter in sight");
        }
        else {
            player.take_damage(player.health().current());
            auto const start = bandit.position().z;
            for (int i = 0; i < 20; ++i)
                world.update(.05F, {});
            check(bandit.position().z < start + 1.F, "a dead shooter is no longer pursued");
        }
    }
}

static void prepare_focus_encounter(TestSaveSlot const &slot)
{
    using namespace lc1;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = c.keyid == 1 ? -1.F : 1.F;
            c.z = c.keyid == 1 ? 60.F : 59.8F;
            c.main_hand = 1001;
        }
        else if (c.keyid == 100024 || c.keyid == 100025) {
            c.combat_behavior = CombatBehavior::Aggressive;
            c.x = 0;
            c.z = c.keyid == 100024 ? 64.F : 65.F;
            c.courage = 1;
        }
        else {
            c.x = 40 + float(c.keyid - 100026);
        }
    }
    Save::write(slot.directory(), data);
}

void remote_morale()
{
    using namespace lc1;
    TestSaveSlot slot;
    for (float range : {800.F, 1200.F}) {
        SimulationSettings settings;
        settings.villager.near_distance = range;
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
        auto &actor =
            world.spawn_npc(3, {.keyid = 200001, .name = "Resting", .morale = .2F, .routing = true},
                            {.position = {-620, 0, -600}});
        world.initial_snapshot();
        for (int i = 0; i < 300; i++)
            world.update(1.F / 15, {});
        check(actor.morale().value() >= .55F && !actor.morale().routing(),
              "an isolated routed soldier recovers out of danger at either simulation rate");
        for (int i = 0; i < 300; i++)
            world.update(1.F / 15, {});
        check(actor.morale().value() == 1.F, "an isolated soldier recovers fully");
    }
}

void personal_targeting()
{
    using namespace lc1;
    TestSaveSlot slot{1001};
    prepare_focus_encounter(slot);
    auto data = Save{slot.directory()}.data();
    auto &relations = data.session.relations.value();
    relations.diplomacy.clear();
    relations.grudges = {{100024, 2}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.05F, {});
    check(world.character({100024}).velocity().x > 0 && !world.character({100025}).engaged() &&
              !world.character({2}).engaged(),
          "a private grudge selects the named opponent without implicating either party");
}

void staggered_reservation()
{
    using namespace lc1;
    TestSaveSlot slot{1001};
    prepare_focus_encounter(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &first = world.character({100024});
    auto &second = world.character({100025});
    first.take_damage(1);
    world.update(.05F, {});
    check(first.reacting_to_hit() && first.velocity().x == 0 && second.velocity().x < 0,
          "a stunned attacker leaves the closest approach available to the other soldier");
}

void combat_focus()
{
    using namespace lc1;
    TestSaveSlot slot{1001};
    prepare_focus_encounter(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &first = world.character(CharacterId{100024});
    auto &second = world.character(CharacterId{100025});
    world.update(.05F, {});
    check(first.velocity().x < 0 && second.velocity().x > 0,
          "two attackers split across two comparably close enemies");
    auto &left = world.character(CharacterId{1});
    left.move(world.continent(), {0, 0, -.3F});
    world.update(.05F, {});
    check(first.velocity().x < 0, "a small distance change does not break focus");
    left.take_damage(left.health().current());
    for (int i = 0; i < 5; ++i)
        world.update(.05F, {});
    check(first.velocity().x > 0, "a dead target loses focus immediately");
}

void battle_scheduling()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        c.courage = 1;
        c.main_hand = 1001;
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = c.keyid == 1 ? -1.F : 1.F;
            c.z = c.keyid == 1 ? 60.F : 59.8F;
        }
        else if (c.keyid == 100024 || c.keyid == 100025) {
            c.combat_behavior = CombatBehavior::Aggressive;
            c.x = 0;
            c.z = c.keyid == 100024 ? 64.F : 65.F;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld small{Save{slot.directory()}, dialog_catalog, fixtures};
    GameWorld large{Save{slot.directory()}, dialog_catalog, fixtures};
    // Distant participants change batching but cannot affect this encounter.
    for (unsigned i = 0; i < 600; ++i)
        large.spawn_npc(1, {.keyid = 1000 + i, .name = "Reinforcement"},
                        {.position = {-270.F + float(i % 30) * 4, 0, 10.F + float(i / 30) * 3}});
    for (int tick = 0; tick < 80; ++tick) {
        small.update(.05F, {});
        large.update(.05F, {});
        for (auto const &c : data.characters) {
            auto const &a = small.character(CharacterId{c.keyid});
            auto const &b = large.character(CharacterId{c.keyid});
            check(a.position() == b.position() && a.body_yaw() == b.body_yaw() &&
                      a.melee().sequence() == b.melee().sequence() &&
                      a.hit_sequence() == b.hit_sequence() &&
                      a.health().current() == b.health().current() &&
                      a.morale().value() == b.morale().value(),
                  "unrelated crowds cannot change focus, pursuit, damage or morale");
        }
    }
    check(small.character(CharacterId{1}).hit_sequence() ||
              small.character(CharacterId{2}).hit_sequence(),
          "attackers actually reach the defending party");
}

void ai_directional_guard()
{
    using namespace lc1;
    TestSaveSlot slot{game::sword.keyid};
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().duels = {{1, 100025}};
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 100025) {
            c.z = 63;
            c.body_yaw = 180;
            c.level = 4;
            c.main_hand = game::sword.keyid;
            c.equipment.clear();
            c.attack_recovery = .3F;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &defender = world.character({100025});
    PlayerControls input{.view = {.look_delta = {-4, 0}, .mouse_enabled = true},
                         .swing_weapon = true,
                         .hold_attack = true};
    world.update(.05F, {{PlayerId{1}, input}});
    world.update(.05F, {});
    auto const snapshot = capture_world(world);
    check(snapshot.character(defender.id()).guard == GuardDirection::Right,
          "a duelist outside a formation publishes the matching guard");
    input.view.look_delta = {};
    input.swing_weapon = input.hold_attack = false;
    input.release_attack = true;
    world.update(.2F, {{PlayerId{1}, input}});
    check(!defender.hit_sequence() && !world.relations().duels.empty(),
          "the AI guard prevents first blood when the player releases the cut");
    world.update(.1F, {});
    check(!defender.guard(), "the duelist lowers its guard when the cut is over");
}

void counter_checkpoint()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.relations.value().duels = {{1, 100025}};
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1)
            c.attack_recovery = 1.F;
        if (c.keyid == 100025) {
            c.z = 63;
            c.body_yaw = 180;
            c.main_hand = 1001;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(.05F, {});
    auto const &counter = world.character(CharacterId{100025});
    check(counter.melee().progress() < 1 &&
              counter.melee().direction() == AttackDirection::Overhead,
          "a recovering opponent invites an overhead counter");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.character(CharacterId{100025}).melee().direction() == AttackDirection::Overhead,
          "reload preserves the direction of an in-flight cut");
    world.update(.3F, {});
    check(world.character(CharacterId{1}).hit_sequence() == 1 && world.relations().duels.empty(),
          "the restored cut resolves first blood");
}

void distant_battle()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.players = {{1, 2}};
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    gang.raid_zone = RaidZone{0, 32, 7};
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 33.2F;
            c.health_lost = c.level.max_health() - 16.F;
            c.courage = 1;
            c.main_hand = 0;
            c.equipment.clear();
            c.bag = {{game::moneta.keyid, 4}};
        }
        if (c.keyid == 100024) {
            c.x = 0;
            c.z = 32;
            c.body_yaw = 180;
            c.main_hand = 1001;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
    }
    auto run = [&](bool save_windup, bool join) {
        Save::write(slot.directory(), data);
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
        auto const attacker = [&]() -> Character & { return world.character(CharacterId{100024}); };
        auto const traveller = [&]() -> Character & { return world.character(CharacterId{1}); };
        int first = 0, ticks = 0;
        std::chrono::steady_clock::duration simulation{};
        while (!traveller().dead() && ticks < 200) {
            auto const start = std::chrono::steady_clock::now();
            world.update(.05F, {});
            simulation += std::chrono::steady_clock::now() - start;
            ++ticks;
            if (save_windup && ticks == 1) {
                check(attacker().melee().progress() < 1 && traveller().health().current() == 16,
                      "raid starts with a windup");
                Save::write(slot.directory(), world.snapshot());
                world.load(Save{slot.directory()});
            }
            if (!first && traveller().health().current() < 16) {
                first = ticks;
                check(traveller().bag().quantity_of(game::moneta.keyid) == 3,
                      "first raid hit transfers one coin");
                if (join) {
                    auto saved = world.snapshot();
                    saved.session.players = {{1, 2}};
                    Save::write(slot.directory(), saved);
                    world.load(Save{slot.directory()});
                }
            }
        }
        check(first > 0 && traveller().dead() && !attacker().dead() &&
                  traveller().bag().quantity_of(game::moneta.keyid) == 2 &&
                  attacker().bag().quantity_of(game::moneta.keyid) == 2,
              "two real blows end the raid and conserve the loot");
        std::cout << "battle observers=" << data.session.players.size() << " reload=" << join
                  << " first=" << first << " final=" << ticks
                  << " update_us=" << std::chrono::duration<double, std::micro>(simulation).count()
                  << '\n';
        return std::pair{first, ticks};
    };
    auto const observed = run(false, false);
    data.session.players.clear();
    check(run(false, false) == observed,
          "unobserved combat matches observed hit and casualty times");
    check(run(true, true) == observed,
          "saving during windup and arriving after contact does not replay the blow");
}

void crossing_columns()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.players.clear();
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    for (auto &c : data.characters) {
        if (c.keyid > 100025)
            continue;
        bool const east = c.party == 1;
        bool const guide = c.keyid == 1 || c.keyid == 100024;
        c.x = east ? -232 : (guide ? -200 : -202);
        c.z = east ? (guide ? 200 : 202) : 168;
        c.base_walk_speed = 1.5F;
        c.main_hand = 1001;
        c.courage = 1;
        c.combat_behavior = CombatBehavior::Aggressive;
        if (guide) {
            c.patrol = true;
            c.journey =
                Journey{1,
                        0,
                        .1F,
                        {{c.x, 0, c.z, 40, false, 0, false},
                         {east ? -168.F : -200.F, 0, east ? 200.F : 232.F, 40, false, 0, false}}};
        }
        else
            c.companion_order = CompanionOrder::Follow;
    }
    auto crossing = [&](bool delay) {
        if (delay) {
            auto &route = *std::ranges::find(data.characters, 100024U, &SerializedCharacter::keyid)
                               ->journey.value();
            route.target = 0;
            route.wait_remaining = 40;
        }
        Save::write(slot.directory(), data);
        GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
        auto &leader = world.character(CharacterId{1});
        auto &escort = world.character(CharacterId{2});
        for (int t = 0; t < 560; ++t) {
            if (t == 12)
                leader.party()->command(leader, escort, CompanionOrder::Wait);
            if (t == 32) {
                check(leader.position().x - escort.position().x > .9F,
                      "a new wait order removes an escort from the active leg");
                leader.party()->command(leader, escort, CompanionOrder::Follow);
            }
            world.update(.05F, {});
            if (std::ranges::any_of(world.characters(),
                                    [](auto const *c) { return c->hit_sequence() != 0; }))
                return true;
        }
        check(leader.position().x > -196, "an empty crossing does not stop the column");
        return false;
    };
    check(crossing(false), "two hostile columns arriving together fight");
    check(!crossing(true), "crossing the same point at different times does not cause a battle");
}

void marching_contact()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.players.clear();
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    gang.raid_zone = RaidZone{0, 32, 6};
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1 || c.keyid == 2) {
            c.x = -32;
            c.z = c.keyid == 1 ? 32 : 34;
            c.base_walk_speed = 1.5F;
            c.main_hand = 0;
            if (c.keyid == 1) {
                c.patrol = true;
                c.journey = Journey{
                    1, 0, .2F, {{-32, 0, 32, 1, false, 0, false}, {32, 0, 32, 1, false, 0, false}}};
                c.bag = {{game::moneta.keyid, 4}};
            }
            else
                c.companion_order = CompanionOrder::Follow;
        }
        if (c.keyid == 100024 || c.keyid == 100025) {
            c.x = 0;
            c.z = c.keyid == 100024 ? 32 : 34;
            c.body_yaw = 90;
            c.courage = 1;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const lead = [&]() -> Character & { return world.character(CharacterId{1}); };
    auto const escort = [&]() -> Character & { return world.character(CharacterId{2}); };
    for (int i = 0; i < 40; ++i)
        world.update(.05F, {});
    check(lead().position().x > -29.2F &&
              std::abs(escort().position().x - lead().position().x) < .01F,
          "the column advances on its clear leg before crossing a cell edge");
    auto const before = lead().position();
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(glm::distance(lead().position(), before) < .001F &&
              escort().companion_order() == CompanionOrder::Follow,
          "mid-leg reload restores a column without jumping ahead");
    for (int i = 0; i < 600 && !lead().hit_sequence(); ++i)
        world.update(.05F, {});
    check(lead().hit_sequence() == 1 && lead().bag().quantity_of(game::moneta.keyid) == 3,
          "crossing the ambush after a region change causes one first hit and theft");
}

void bandit_ambush()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    gang.raid_zone = RaidZone{0, 58, 5};
    for (auto &c : data.characters) {
        if (c.keyid == 1)
            c.bag = {{1, 3}};
        if (c.keyid >= 100025) {
            c.x = 30 + float(c.keyid - 100025) * 2;
            c.z = 64;
        }
        if (c.keyid == 2)
            c.x = 20;
        if (c.keyid == 100024) {
            c.x = 0;
            c.z = 58;
            c.body_yaw = 180;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    constexpr CharacterId robber{100024};
    auto &player = world.player(id);
    auto &outlaw = world.character(robber);
    world.update(.2F, {});
    check(!world.is_hostile(outlaw, player) && !outlaw.moving(),
          "a visible traveller outside the ambush zone is left alone");
    player.move(world.continent(), {0, 0, -2});
    check(world.is_hostile(outlaw, player) && world.is_hostile(player, outlaw),
          "the group can be identified and attacked on entering the ambush");
    auto const initial = outlaw.position().z;
    for (int i = 0; i < 180 && !player.hit_sequence(); ++i)
        world.update(.02F, {});
    check(outlaw.position().z > initial && player.hit_sequence() &&
              player.bag().quantity_of(1) == 2 && outlaw.bag().quantity_of(1) == 1,
          "a bandit closes on a weaker traveller and steals actual money");
    check(world.relations().wanted(robber.value, 1),
          "an ambush is a crime even though the victim can defend themselves");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.character(robber).party()->raid_zone() &&
              world.character(robber).bag().quantity_of(1) == 1,
          "outlaw territory and loot survive save/load");
    // Run the same encounter with and without a nearby observer.
    auto encounter = data;
    std::ranges::find(encounter.characters, 1U, &SerializedCharacter::keyid)->z = 60;
    auto &observer = *std::ranges::find(encounter.characters, 2U, &SerializedCharacter::keyid);
    observer.companion_order = CompanionOrder::None;
    encounter.session.players = {{1, 2}};
    auto run = [&] {
        Save::write(slot.directory(), encounter);
        world.load(Save{slot.directory()});
        auto &victim = world.character(CharacterId{1});
        int ticks = 0;
        while (ticks < 180 && !victim.hit_sequence()) {
            world.update(.05F, {});
            ++ticks;
        }
        check(victim.hit_sequence() && victim.bag().quantity_of(1) == 2,
              "an NPC traveller suffers one theft");
        return std::pair{ticks, victim.health().current()};
    };
    auto const near = run();
    encounter.session.players.clear();
    check(run() == near, "an unseen raid has the same first hit time and damage");
    auto const remaining = world.character(robber).attack_recovery();
    check(remaining > 0, "the hit starts recovery");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(std::abs(world.character(robber).attack_recovery() - remaining) < .001F,
          "reloading preserves attack recovery");
    world.update(.05F, {});
    check(world.character(CharacterId{1}).health().current() == near.second &&
              world.character(robber).bag().quantity_of(1) == 1,
          "a resolved raid hit is not replayed");
    auto &escort = *std::ranges::find(data.characters, 2U, &SerializedCharacter::keyid);
    escort.x = 2;
    escort.z = 61;
    std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid)->z = 62;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    world.update(.15F, {});
    check(world.character(robber).position().z < initial,
          "a lone bandit runs from a stronger local group");
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::Truce}};
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    check(!world.is_hostile(world.character(robber), world.player(id)),
          "a truce suspends local raids");
}

void social_rules()
{
    using namespace lc1;
    TestSaveSlot slot{1001};
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    auto &merchant = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    merchant.z = 63;
    auto &guard = *std::ranges::find(data.characters, 100024U, &SerializedCharacter::keyid);
    guard.x = 3;
    guard.combat_behavior = CombatBehavior::Defensive;
    constexpr CharacterId customer{1}, seller{100025}, watch{100024};
    constexpr PlayerId player{1};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto command = [&](SocialAction action, std::uint32_t target) {
        world.update(0, {{player, {.social = SocialRequest{action, target}}}});
    };
    auto hostile = [&](CharacterId a, CharacterId b) {
        return world.is_hostile(world.character(a), world.character(b));
    };
    auto reload = [&]() {
        Save::write(slot.directory(), world.snapshot());
        world.load(Save{slot.directory()});
    };
    auto strike = [&]() {
        update_world(world, 0, {.player_intent = {.swing_weapon = true}});
        world.update(0.3F, {});
    };
    auto &actor = world.character(customer);
    auto &npc = world.character(seller);
    check(actor.bag().add(game::moneta, 2) && npc.bag().add(game::wood, 2), "stock a trading pair");
    command(SocialAction::Trade, seller.value);
    check(actor.bag().quantity_of(game::wood.keyid) == 1 &&
              npc.bag().quantity_of(game::moneta.keyid) == 1 &&
              world.relations().relation(2, 1).opinion > 0,
          "trade exchanges resources and improves opinion");
    for (int i = 0; i < 12; ++i)
        command(SocialAction::Insult, 2);
    command(SocialAction::Trade, seller.value);
    check(actor.bag().quantity_of(game::wood.keyid) == 1 && !hostile(customer, seller) &&
              world.relations().relation(1, 2).opinion == -100,
          "embargo without war and opinion floor");
    command(SocialAction::Grudge, seller.value);
    reload();
    check(hostile(customer, seller) && !hostile(seller, customer) && !hostile(watch, customer),
          "personal hostility remains directional across reload");
    strike();
    check(hostile(watch, customer) && !hostile(watch, CharacterId{2}),
          "a hit on an ordinary member brings the party against the attacker alone");
    world.load(Save{slot.directory()});
    command(SocialAction::Forgive, seller.value);
    command(SocialAction::Duel, seller.value);
    check(hostile(seller, customer) && !hostile(watch, customer), "duel is private");
    strike();
    check(world.character(seller).hit_sequence() > 0 && !hostile(seller, customer) &&
              world.relations().crimes.empty(),
          "first blood ends duel without a crime");
    command(SocialAction::War, 2);
    reload();
    check(hostile(customer, seller), "declare war");
    command(SocialAction::Truce, 2);
    check(!hostile(customer, seller), "truce ends war");
    command(SocialAction::Peace, 2);
    command(SocialAction::Raid, 2);
    check(hostile(customer, seller) && !hostile(seller, customer),
          "raid initiates one-sided hostility");
    command(SocialAction::Alliance, 2);
    check(!hostile(customer, seller), "allies cannot be raided");

    Relations state;
    state.diplomacy = {{2, 3, 0, DiplomaticStatus::War}};
    data.session.relations = state;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    command(SocialAction::Alliance, 3);
    check(hostile(customer, seller) && hostile(seller, customer), "direct ally joins war");
    command(SocialAction::Truce, 2);
    check(!hostile(customer, seller), "explicit truce overrides allied war");
    state.diplomacy.clear();
    state.guards = {watch.value};
    // Isolate the arrest: a nearby escort can intercept the guard and draw pursuit.
    std::ranges::find(data.characters, 2U, &SerializedCharacter::keyid)->x = 40;
    data.session.relations = state;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    strike();
    reload();
    check(world.relations().wanted(1, 2) && hostile(watch, customer) && !hostile(seller, customer),
          "guard remembers a crime after local hostility expires");
    command(SocialAction::PayFine, 2);
    check(capture_world(world).players.at(player).feedback.result == ActionResult::Funds,
          "failed payment explains insufficient funds");
    auto &wanted = world.character(customer);
    for (int i = 0; i < 200 && !wanted.hit_sequence(); ++i)
        world.update(.02F, {});
    check(wanted.hit_sequence() && !wanted.detained() && !wanted.dead(),
          "guard fights instead of arresting on contact");
    auto const before = wanted.position();
    update_world(world, .05F, {.player_intent = {.move = {0, 1}}});
    check(wanted.position() != before, "a standing offender can move after a guard hit");
    wanted.take_damage(wanted.health().current() - 1);
    for (int i = 0; i < 250 && !world.character(customer).detained(); ++i)
        world.update(0.02F, {});
    check(!wanted.dead() && world.character(customer).detained() && !world.relations().wanted(1, 2),
          "guard arrests insolvent offender");
    reload();
    check(world.character(customer).detained() && !world.character(customer).can_act(),
          "detention is restored before the first tick");
    world.update(0.01F, {});
    check(world.character(customer).detained(), "detention survives reload");
    auto const held = world.character(customer).position();
    update_world(world, .1F, {.player_intent = {.move = {0, 1}}});
    check(world.character(customer).position() == held, "detention prevents movement after defeat");
    world.update(20, {});
    check(!world.character(customer).detained() && !hostile(watch, customer),
          "release ends pursuit");
    auto const freed = world.character(customer).position();
    update_world(world, .1F, {.player_intent = {.move = {0, 1}}});
    check(world.character(customer).position() != freed, "movement resumes after release");
    auto reset = [&] {
        data.session.relations = state;
        Save::write(slot.directory(), data);
        world.load(Save{slot.directory()});
    };
    state.guards = {seller.value};
    guard.x = 30;
    reset();
    auto &solvent = world.character(customer);
    check(solvent.bag().add(game::moneta, 10), "fund suspect");
    strike();
    check(world.relations().wanted(customer.value, 2) && !solvent.detained(),
          "hitting a guard does not trigger automatic contact collection");
    for (int i = 0; i < 250 && !solvent.hit_sequence(); ++i)
        world.update(.02F, {});
    check(solvent.hit_sequence() && world.relations().wanted(customer.value, 2) &&
              solvent.bag().quantity_of(1) == 10,
          "assaulted guard fights even when the offender can pay");
    command(SocialAction::PayFine, 2);
    check(!world.relations().wanted(customer.value, 2) && !hostile(seller, customer),
          "payment stops pursuit");
    state.guards = {watch.value};
    guard.x = 2.5F;
    state.diplomacy = {{1, 2, -80, DiplomaticStatus::Peace}};
    reset();
    auto const origin = world.character(customer).position();
    update_world(world, 0.1F, {.player_intent = {.move = {1, 0}}});
    check(world.character(customer).position().x > origin.x,
          "poor relations do not suppress movement");
    auto const approached = world.character(customer).position();
    command(SocialAction::Improve, 2);
    update_world(world, 0.1F, {.player_intent = {.move = {1, 0}}});
    check(world.character(customer).position().x > approached.x,
          "improving relations preserves passage");
    state.guards.clear();
    state.diplomacy = {{1, 2, 30, DiplomaticStatus::Alliance}};
    reset();
    strike();
    check(world.character(seller).hit_sequence() == 1 && !hostile(customer, seller) &&
              world.relations().crimes.empty(),
          "one allied accident is tolerated");
    world.update(2.5F, {});
    strike();
    check(hostile(customer, seller) && world.relations().wanted(1, 2),
          "repeated allied hits provoke a response");
    auto const fine = world.relations().crimes.front().fine;
    check(world.character(customer).bag().add(game::moneta, fine), "fund fine");
    command(SocialAction::PayFine, 2);
    check(!world.relations().wanted(1, 2) &&
              world.character(customer).bag().quantity_of(game::moneta.keyid) == 0 &&
              world.relations().crimes.front().assaults == 1,
          "payment clears warrant but keeps record");
    state.diplomacy.clear();
    state.raids = {{watch.value, 1}};
    merchant.z = 40;
    reset();
    check(world.character(customer).bag().add(game::moneta, 1), "fund raid target");
    for (int i = 0; i < 150 && !world.character(customer).hit_sequence(); ++i)
        world.update(0.02F, {});
    check(world.character(watch).bag().quantity_of(game::moneta.keyid) == 1 &&
              world.character(customer).bag().quantity_of(game::moneta.keyid) == 0 &&
              world.relations().wanted(watch.value, 1),
          "raider targets a neutral and takes real currency");
    state.raids.clear();
    merchant.z = 63;
    std::ranges::find(data.weapons, 1001U, &SerializedWeapon::keyid)->attack = 10000;
    reset();
    command(SocialAction::Duel, seller.value);
    strike();
    check(!world.character(seller).dead() && !hostile(customer, seller),
          "duel cannot kill a participant");
    reset();
    strike();
    reload();
    check(world.character(seller).dead() && world.relations().crimes.front().murders == 1 &&
              world.relations().resents(watch.value, 1) &&
              !world.relations().resents(1, watch.value),
          "witness remembers a murder after reload");
}

void neutral_accident()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    auto &npc = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    npc.z = 65;
    npc.main_hand = 1001;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &attacker = world.character(CharacterId{npc.keyid});
    auto &leader = world.player(PlayerId{1});
    auto &escort = world.character(CharacterId{2});
    auto strike = [&] {
        auto const health = leader.health().current();
        apply_character_intent(attacker, 0, world.continent(), {.swing_weapon = true});
        world.update(.3F, {});
        check(leader.health().current() < health, "the neutral NPC's swing hits the leader");
    };
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt)
            world.update(6.F, {});
        strike();
        check(!world.is_hostile(leader, attacker) && !world.is_hostile(escort, attacker) &&
                  world.relations().crimes.empty(),
              "an isolated neutral hit causes damage without a party feud or crime");
    }
    world.update(2.5F, {});
    strike();
    check(world.is_hostile(escort, attacker) && world.relations().wanted(npc.keyid, 1),
          "a repeat hit within the warning window provokes the party and incurs a fine");
}

void party_hostility()
{
    using namespace lc1;
    TestSaveSlot slot{1001};
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    auto record = [&](unsigned id) -> SerializedCharacter & {
        return *std::ranges::find(data.characters, id, &SerializedCharacter::keyid);
    };
    auto &merchant = record(100025);
    merchant.z = 63;
    merchant.courage = .1F;
    merchant.main_hand = 0;
    auto &guard = record(100024);
    guard.x = 4;
    guard.combat_behavior = CombatBehavior::Defensive;
    auto &ally = record(2);
    ally.x = -4;
    ally.combat_behavior = CombatBehavior::Defensive;
    auto &party = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    std::erase(party.members, 100026U);
    party.captives.push_back(100026);
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &player = world.player(PlayerId{1});
    auto &victim = world.character(CharacterId{merchant.keyid});
    auto &escort = world.character(CharacterId{guard.keyid});
    auto &friend_npc = world.character(CharacterId{ally.keyid});
    check(!world.is_hostile(player, victim), "same-faction strangers start at peace");
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    for (int i = 0; i < 20; ++i)
        world.update(0.02F, {});
    check(world.is_hostile(player, victim) && world.is_hostile(escort, friend_npc) &&
              !world.is_hostile(player, friend_npc),
          "a hit involves both parties without turning allies hostile");
    check(!world.is_hostile(player, world.character(CharacterId{100026})),
          "a captive does not inherit a party feud");
    Save::write(slot.directory(), world.snapshot());
    GameWorld restored{Save{slot.directory()}, dialog_catalog, fixtures};
    check(!restored.is_hostile(restored.player(PlayerId{1}), restored.character(victim.id())),
          "temporary conflict is not persisted");
    for (int i = 0; i < 30; ++i)
        world.update(0.02F, {});
    check(victim.position().z < merchant.z && escort.position().x < guard.x &&
              friend_npc.position().x > ally.x,
          "civilian flees while both sides close in");
    for (int i = 0; i < 100 && player.hit_sequence() == 0; ++i)
        world.update(0.02F, {});
    check(player.hit_sequence() > 0 && escort.melee().sequence() > 0,
          "guard pursues and lands a melee hit");
    for (auto *c : world.characters())
        if (c->party() == victim.party())
            c->take_damage(c->health().maximum());
    world.update(11, {});
    check(!world.is_hostile(player, victim), "losing contact ends the party conflict");

    // Same encounter, same party and equipment. Courage changes the response.
    merchant.courage = .95F;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    for (int i = 0; i < 80 && !world.character(CharacterId{merchant.keyid}).melee().sequence(); ++i)
        world.update(.02F, {});
    check(world.character(CharacterId{merchant.keyid}).melee().sequence() > 0,
          "a courageous unarmed victim fights back against an armed attacker");

    // Both leaders participate. Their defensive members should fight even when the
    // nearest injured bystander is their own leader.
    guard.x = 0;
    guard.z = 63;
    guard.combat_behavior = CombatBehavior::Defensive;
    merchant.x = 2;
    merchant.z = 64;
    merchant.main_hand = 1004;
    merchant.courage = .9F;
    merchant.combat_behavior = CombatBehavior::Defensive;
    ally.x = -2;
    ally.courage = .9F;
    ally.combat_behavior = CombatBehavior::Defensive;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    world.update(0.3F, {});
    auto const &defender = world.character(CharacterId{merchant.keyid});
    auto const &support = world.character(CharacterId{ally.keyid});
    auto const &attacker = world.player(PlayerId{1});
    for (int tick = 0; tick < 100 && (!attacker.hit_sequence() || !support.melee().sequence());
         ++tick)
        world.update(0.02F, {});
    check(support.melee().sequence() > 0, "defensive member joins the leader's attack");
    check(defender.melee().sequence() > 0 && attacker.hit_sequence() > 0 &&
              defender.loadout().main_hand() &&
              defender.loadout().main_hand()->definition().keyid() == 1004,
          "defensive member defends a hit leader unarmed without losing equipped gear");

    guard.x = 4;
    guard.z = 64;
    merchant.x = 0;
    merchant.main_hand = 1001;
    ally.combat_behavior = CombatBehavior::Defensive;
    merchant.z = 40;
    ally.x = 0;
    ally.z = 63;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    world.update(0.3F, {});
    auto &teammate = world.character(CharacterId{ally.keyid});
    check(teammate.hit_sequence() > 0 && !world.is_hostile(world.player(PlayerId{1}), teammate),
          "friendly fire hurts without starting a feud");
    merchant.z = 63;
    merchant.courage = .1F;
    ally.x = -4;
    ally.z = 64;
    party.faction = 2;
    std::ranges::find(data.factions, 2U, &SerializedFaction::keyid)->wars =
        std::vector<std::uint32_t>{1};
    guard.combat_behavior = CombatBehavior::Aggressive;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto &soldier = world.character(CharacterId{guard.keyid});
    auto &leader = world.player(PlayerId{1});
    check(world.is_hostile(soldier, leader) && world.is_hostile(leader, soldier),
          "war survives round trip in both directions");
    check(!world.is_hostile(leader, world.character(CharacterId{100026})),
          "captives do not inherit wars");
    auto &civilian = world.character(CharacterId{merchant.keyid});
    check(world.dialogs().can_start(leader, civilian),
          "fixture permits conversation before perception");
    world.update(0.1F, {});
    check(!world.dialogs().can_start(leader, civilian),
          "cannot start dialogue with a fleeing civilian");
    check(soldier.position().x < guard.x &&
              world.character(CharacterId{ally.keyid}).position().x == ally.x,
          "aggressive soldiers initiate combat while defensive allies wait");
    std::ranges::find(data.factions, 1U, &SerializedFaction::keyid)->wars =
        std::vector<std::uint32_t>{2};
    bool rejected = false;
    try {
        Save::write(slot.directory(), data);
    }
    catch (Error const &) {
        rejected = true;
    }
    check(rejected, "duplicate declarations of the same war are rejected");
}

} // namespace tests
