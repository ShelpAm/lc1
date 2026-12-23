#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace tests {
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
    wanted.take_damage(wanted.health() - 1);
    for (int i = 0; i < 250 && !world.character(customer).detained(); ++i)
        world.update(0.02F, {});
    check(!wanted.dead() && world.character(customer).detained() && !world.relations().wanted(1, 2),
          "guard arrests insolvent offender");
    reload();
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
        auto const health = leader.health();
        apply_character_intent(attacker, 0, world.continent(), {.swing_weapon = true});
        world.update(.3F, {});
        check(leader.health() < health, "the neutral NPC's swing hits the leader");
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
    check(player.hit_sequence() > 0 && escort.attack_sequence() > 0,
          "guard pursues and lands a melee hit");
    for (auto *c : world.characters())
        if (c->party() == victim.party())
            c->take_damage(c->max_health());
    world.update(11, {});
    check(!world.is_hostile(player, victim), "losing contact ends the party conflict");

    // Both leaders participate. Their passive members should fight even when the
    // nearest injured bystander is their own leader.
    guard.x = 0;
    guard.z = 63;
    guard.combat_behavior = CombatBehavior::Passive;
    merchant.x = 2;
    merchant.z = 64;
    merchant.main_hand = 1004;
    merchant.combat_behavior = CombatBehavior::Passive;
    ally.x = -2;
    ally.combat_behavior = CombatBehavior::Passive;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    world.update(0.3F, {});
    auto const &defender = world.character(CharacterId{merchant.keyid});
    auto const &support = world.character(CharacterId{ally.keyid});
    auto const &attacker = world.player(PlayerId{1});
    for (int tick = 0; tick < 100 && (!attacker.hit_sequence() || !support.attack_sequence());
         ++tick)
        world.update(0.02F, {});
    check(support.attack_sequence() > 0, "passive member joins the leader's attack");
    check(defender.attack_sequence() > 0 && attacker.hit_sequence() > 0 && defender.main_hand() &&
              defender.main_hand()->definition().keyid() == 1004,
          "passive member defends a hit leader unarmed without losing equipped gear");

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
