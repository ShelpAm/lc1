#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"

namespace tests {
using namespace lc1;

namespace {
struct Expedition {
    TestSaveSlot slot;
    SerializedWorld data = Save{slot.directory()}.data();

    Expedition()
    {
        data.session.example = 0;
        data.session.campaign = Campaign{.hour = 9,
                                         .markets = {{100025, 0, 0, 0, 0}},
                                         .camps = {},
                                         .reports = {},
                                         .wounded = {},
                                         .horses = {}};
        for (auto &c : data.characters) {
            c.companion_order = CompanionOrder::None;
            if (c.keyid == 1)
                c.bag = {{1, 50}, {2, 2}};
            if (c.keyid == 100025) {
                c.main_hand = 1001;
                c.bag = {{1, 15}, {10, 3}, {1001, 1}};
            }
        }
    }

    GameWorld start()
    {
        Save::write(slot.directory(), data);
        SimulationSettings settings;
        settings.world.seconds_per_hour = 1;
        return GameWorld{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    }
};

void order(GameWorld &w, SocialAction a, unsigned y = 100025, unsigned item = 0)
{
    w.update(.01F, {{PlayerId{1}, {.social = SocialRequest{a, y, item}}}});
}
} // namespace

void campaign_market()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    order(w, SocialAction::Buy, 100025, 1001);
    check(p.bag().quantity_of(1001) == 1 && v.bag().quantity_of(1) == 21,
          "merchant exchanges sword for gold");
    order(w, SocialAction::Sell, 100025, 1001);
    check(v.bag().quantity_of(1001) == 1 && p.bag().quantity_of(1) == 49,
          "merchant buys sword back");
    order(w, SocialAction::PurchaseLand);
    order(w, SocialAction::ExpandFarm);
    for (int i = 0; i < 121; ++i)
        w.update(.1F, {});
    order(w, SocialAction::Harvest);
    check(w.campaign()->markets.front().harvest == 1 && p.bag().quantity_of(10) == 1,
          "two fields produce two sacks in twelve hours");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    check(w.campaign()->markets.front().owner == 1 && w.campaign()->reports.front().trust == 2,
          "land and reputation survive reload");
}

void campaign_loot()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    v.take_damage(v.health().maximum());
    order(w, SocialAction::Loot, 100025, 1001);
    order(w, SocialAction::Loot, 100025, 1001);
    order(w, SocialAction::Loot, 100025, 1001);
    check(!v.loadout().main_hand() && !v.bag().quantity_of(1001) && p.bag().quantity_of(1001) == 2,
          "cannot take same sword twice");
}

void campaign_horse()
{
    Expedition game;
    auto w = game.start();
    order(w, SocialAction::BuyHorse);
    order(w, SocialAction::Ride);
    check(w.campaign()->horses.front().rider == 1, "mount purchased horse");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &p = w.player(PlayerId{1});
    auto start = p.position();
    update_world(w, .2F, {.player_intent = {.move = {1, 0}}});
    check(glm::distance(p.position(), start) > p.walk_speed() * .3F,
          "rider travels faster after reload");
    order(w, SocialAction::Ride);
    auto const parked = w.campaign()->horses.front();
    check(!parked.rider && glm::distance(p.position(), parked.position()) > .7F,
          "dismount beside horse");
    auto away = glm::normalize(p.position() - parked.position());
    p.move(w.continent(), away * 3.F);
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider &&
              glm::distance(p.position(), parked.position()) > Horse::reach,
          "cannot mount from a distance");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &walker = w.player(PlayerId{1});
    auto const restored = w.campaign()->horses.front();
    check(restored.position() == parked.position() && restored.yaw == parked.yaw &&
              restored.keyid == parked.keyid && !restored.rider,
          "unattended horse keeps its position, heading and identity");
    walker.move(w.continent(), -away * 3.F);
    order(w, SocialAction::Ride);
    check(w.campaign()->horses.front().rider == 1 &&
              glm::distance(walker.position(), parked.position()) < .01F,
          "return to the same horse to mount");
}

void campaign_horse_wall()
{
    Expedition game;
    std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid)->x = -30;
    game.data.session.campaign->horses = {{1, 1, 0, -28.4F, 0, 64, 90}};
    Save::write(game.slot.directory(), game.data);
    std::vector<ContinentBlock> wall{{{-29.3F, 0, 31}, {-29.1F, 3, 33}}};
    GameWorld w{Save{game.slot.directory()}, dialog_catalog, fixtures, wall};
    w.update(.05F, {});
    check(w.player(PlayerId{1}).on_ground() &&
              glm::distance(w.player(PlayerId{1}).position(),
                            w.campaign()->horses.front().position()) < Horse::reach,
          "rider is otherwise in reach");
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider, "cannot mount through a wall");
}

void campaign_horse_collision()
{
    Expedition game;
    game.data.session.campaign->horses = {{1, 1, 0, 1.2F, 0, 64, 0}};
    auto w = game.start();
    for (int i = 0; i < 20; ++i)
        update_world(w, .1F, {.player_intent = {.move = {1, 0}}});
    auto &p = w.player(PlayerId{1});
    check(p.position().x > 0 && p.position().x < .6F,
          "unmounted horse blocks walking through its body");
}

void campaign_horse_melee()
{
    Expedition game;
    auto &p = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    p.main_hand = 1001;
    auto &sword = *std::ranges::find(game.data.weapons, 1001U, &SerializedWeapon::keyid);
    sword.attack = 15;
    sword.range = 1.8F;
    std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid)->x = 16;
    game.data.session.campaign->horses = {{1, 1, 0, 0, 0, 62.65F, 90}};
    auto w = game.start();
    update_world(w, .25F, {.player_intent = {.swing_weapon = true}});
    auto const &horse = w.campaign()->horses.front();
    check(horse.hp() == Horse::max_health - 15,
          "only one hit for several blade samples and overlapping hitboxes");
    auto before = horse.position();
    for (int i = 0; i < 4; ++i)
        w.update(.05F, {});
    check(horse.position().z < before.z - .3F && horse.ai.value().flee_seconds > 0,
          "an injured horse flees the attacker");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto const &loaded = w.campaign()->horses.front();
    auto parked = loaded.position();
    w.update(.1F, {});
    check(loaded.hp() == Horse::max_health - 15 && loaded.position().z < parked.z,
          "injury and flight survive a save");
    for (int i = 0; i < 50; ++i)
        w.update(.1F, {});
    check(loaded.speed.value() == 0, "horse settles after leaving danger");
}

namespace {
void prepare_mounted_target(Expedition &game, float damage)
{
    auto &shooter = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    shooter.main_hand = game::bow.keyid;
    shooter.bag = {{game::arrow.keyid, 5}};
    auto &bow = *std::ranges::find(game.data.weapons, game::bow.keyid, &SerializedWeapon::keyid);
    bow.attack = damage;
    auto &rider = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
    rider.z = 56;
    rider.body_yaw = 90;
    rider.main_hand = 0;
    rider.equipment.clear();
    game.data.session.campaign->horses = {{1, 100025, 100025, 0, 0, 56, 90}};
}

void shoot(GameWorld &world, float pitch)
{
    update_world(world, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
    update_world(world, .01F,
                 {.player_intent = {.release_attack = true, .point_direction = {0, pitch, -1}}});
    for (int i = 0; i < 8; ++i)
        world.update(.05F, {});
}
} // namespace

void campaign_horse_arrow()
{
    Expedition game;
    prepare_mounted_target(game, 16);
    auto w = game.start();
    auto &rider = w.character({100025});
    rider.set_controller(nullptr);
    auto hp = rider.health().current();
    shoot(w, -.05F);
    auto const &mount = w.campaign()->horses.front();
    check(mount.hp() < Horse::max_health && mount.hp() > 0 && mount.rider == 100025 &&
              rider.health().current() == hp,
          "low arrow hits horse and leaves rider mounted");
    check(std::ranges::any_of(w.dropped_items(),
                              [](auto &item) {
                                  auto &hit = item.impact.value();
                                  return hit && hit->horse.value() == 1 && !hit->attached;
                              }),
          "arrow belongs to horse even with an overlapping character ID");
    auto horse_hp = mount.hp();
    shoot(w, .055F);
    check(rider.health().current() < hp && mount.hp() == horse_hp, "high arrow strikes only rider");
}

void campaign_horse_fall()
{
    Expedition game;
    prepare_mounted_target(game, 160);
    auto w = game.start();
    auto &rider = w.character({100025});
    rider.set_controller(nullptr);
    auto hp = rider.health().current();
    shoot(w, -.05F);
    auto const &mount = w.campaign()->horses.front();
    check(mount.dead() && !mount.rider && rider.health().current() == hp &&
              rider.fall().remaining > 0 && rider.incapacitated() && !rider.detained(),
          "killing horse throws rider without passing damage to them");
    check(glm::distance(mount.position(), rider.position()) > .7F, "rider lands beside horse");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &fallen = w.character({100025});
    check(fallen.fall().remaining > 0 && !fallen.can_act() && !fallen.detained() &&
              !fallen.wounded() && w.campaign()->horses.front().dead(),
          "fall and death survive reload");
    for (int i = 0; i < 20; ++i)
        w.update(.1F, {});
    check(!fallen.incapacitated() && fallen.fall().remaining == 0 && !fallen.dead(),
          "rider can act after getting up");
}

void campaign_moving_fall()
{
    Expedition game;
    prepare_mounted_target(game, 160);
    auto w = game.start();
    auto &rider = w.character({100025});
    TestCharacterController run{CharacterIntent{.move = {0, 1}}};
    RestoreCharacterController restore{rider, rider.controller()};
    rider.set_controller(nullptr);
    update_world(w, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
    update_world(w, .01F,
                 {.player_intent = {.release_attack = true, .point_direction = {0, -.06F, -1}}});
    rider.set_controller(&run);
    auto const &horse = w.campaign()->horses.front();
    for (int i = 0; i < 10 && !horse.dead(); ++i)
        w.update(.05F, {});
    check(horse.dead() && rider.fall().vz > 0 && horse.position().z > 56,
          "fall inherits the horse's last horizontal velocity");
    auto start = rider.position();
    w.update(.1F, {});
    check(rider.position().z > start.z && rider.incapacitated(),
          "thrown rider continues forward under inertia");
    for (int i = 0; i < 6; ++i)
        w.update(.1F, {});
    check(!rider.moving() && rider.incapacitated(), "input cannot move the rider before recovery");
    for (int i = 0; i < 14; ++i)
        w.update(.1F, {});
    check(rider.moving() && !rider.incapacitated(), "controls resume after the rider gets up");
}

void campaign_horse_replacement()
{
    Expedition game;
    auto &h = game.data.session.campaign->horses.emplace_back(Horse{5, 1, 0, 1, 0, 64, 0});
    h.health = Health{Horse::max_health};
    auto w = game.start();
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider, "a dead horse cannot be mounted");
    order(w, SocialAction::BuyHorse);
    auto next = w.campaign()->horse_for(1);
    check(next && !next->dead() && next->keyid != 5 && w.campaign()->horses.front().dead(),
          "purchase a new horse without resurrecting the old one");
}

void campaign_charge()
{
    Expedition game;
    auto &leader = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    leader.main_hand = 1001;
    auto &weapon = *std::ranges::find(game.data.weapons, 1001U, &SerializedWeapon::keyid);
    weapon.attack = 10;
    weapon.range = 1.7F;
    auto w = game.start();
    order(w, SocialAction::BuyHorse);
    order(w, SocialAction::Ride);
    auto &p = w.player(PlayerId{1});
    auto &enemy = w.character({100025});
    auto start = p.position();
    enemy.move(w.continent(), {p.position().x - enemy.position().x, 0, 0});
    auto hp = enemy.health().current();
    update_world(w, .26F, {.player_intent = {.move = {0, -1}, .swing_weapon = true}});
    check(p.position().z < start.z - .5F && hp - enemy.health().current() > 10,
          "moving rider strikes without stopping and gains impact damage");
}

void campaign_escape()
{
    Expedition game;
    game.data.session.campaign->wounded = {{1, 100024, 5}};
    auto w = game.start();
    order(w, SocialAction::Escape);
    check(w.campaign()->wounded.empty() && w.player(PlayerId{1}).bag().quantity_of(1) == 45 &&
              w.character({100024}).bag().quantity_of(1) >= 5,
          "escape transfers purse to captor");
}

void campaign_capture()
{
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{0, 62, 8};
    gang.faction = 2;
    auto &target = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
    target.z = 63;
    target.health_lost = target.level.max_health() - 11;
    target.main_hand = 0;
    auto &leader = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    leader.main_hand = 1001;
    auto &vendor = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    vendor.x = 2;
    vendor.bag = {{1, 15}};
    game.data.session.campaign->markets.front().vendor = 2;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto level = p.level().value();
    update_world(w, 0, {.player_intent = {.swing_weapon = true}});
    w.update(.3F, {});
    check(!w.campaign()->wounded.empty() && w.character({100025}).incapacitated() &&
              w.character({100025}).wounded() && !w.character({100025}).detained() &&
              p.level().value() > level,
          "hostile melee defeat wounds enemy and raises level");
    order(w, SocialAction::Capture);
    check(p.party()->has_captive({100025}), "wounded raider becomes a prisoner");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &actor = w.player(PlayerId{1});
    auto before = actor.bag().quantity_of(1);
    order(w, SocialAction::Ransom);
    order(w, SocialAction::Ransom);
    check(!actor.party()->has_captive({100025}) && actor.bag().quantity_of(1) == before + 6 &&
              w.character({2}).bag().quantity_of(1) == 9,
          "ransom releases once and costs the broker six");
}

void campaign_outpost()
{
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{0, 64, 5};
    auto &vendor = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    vendor.x = 2;
    auto &state = *game.data.session.campaign;
    state.markets.front().vendor = 2;
    state.camps = {{3, 0, 0, 0, 0}};
    auto w = game.start();
    order(w, SocialAction::Commission, 3);
    auto reward = w.campaign()->camps[0].reward;
    check(reward > 0, "local broker posts a bounty");
    order(w, SocialAction::Claim, 3);
    check(!w.campaign()->camps[0].ruler, "cannot claim defended camp");
    for (auto *a : w.characters())
        if (a->party()->keyid() == 3)
            a->take_damage(a->health().maximum());
    order(w, SocialAction::Claim, 3);
    order(w, SocialAction::Collect, 3);
    order(w, SocialAction::Collect, 3);
    check(w.campaign()->camps[0].ruler == 1 &&
              w.player(PlayerId{1}).bag().quantity_of(1) == 50 + reward,
          "leader receives contract once after claiming camp");
    for (int i = 0; i < 241; ++i)
        w.update(.1F, {});
    check(w.player(PlayerId{1}).bag().quantity_of(1) == 53 + reward,
          "defended camp pays its garrison");
    auto count = w.characters().size();
    for (auto *a : w.characters())
        if (a->party()->keyid() == 1)
            a->move(w.continent(), {12, 0, 0});
    for (int i = 0; i < 241; ++i)
        w.update(.1F, {});
    check(w.characters().size() == count + 1 && !w.campaign()->camps[0].ruler,
          "abandoned camp attracts new raiders");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    check(w.characters().size() == count + 1, "new raider survives reload");
}

void wound_and_detention()
{
    Expedition game;
    // This fixture advances one campaign hour per second. Each character recovers
    // from one restriction while the other is still active.
    game.data.session.campaign->wounded = {{1, 0, .25F}, {2, 0, 1.F}};
    game.data.session.relations.value().crimes = {{.offender = 1, .faction = 2, .sentence = 1.F},
                                                  {.offender = 2, .faction = 2, .sentence = .25F}};
    auto world = game.start();
    auto const &player = world.character({1});
    auto const &member = world.character({2});
    check(player.wounded() && player.detained() && member.wounded() && member.detained(),
          "load restores both restrictions");
    world.update(.5F, {});
    check(!player.wounded() && player.detained() && !player.can_act(),
          "recovering from a wound does not end detention");
    check(member.wounded() && !member.detained() && !member.can_act(),
          "serving a sentence does not heal a wound");
    world.update(.5F, {});
    check(player.can_act() && member.can_act(), "both restrictions have expired");
}

void campaign_supply()
{
    Expedition game;
    auto &member = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    member.x = 2;
    member.health_lost = 70.F;
    game.data.session.campaign->wounded = {{2, 0, 3}};
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &m = w.character({2});
    check(m.wounded() && !m.can_act() && !m.detained(),
          "a restored wound blocks action independently of detention");
    check(p.bag().add(game::meal, 1) && p.bag().add(game::sword, 1), "carry supplies");
    order(w, SocialAction::Tend, 2);
    order(w, SocialAction::Supply, 2, 1001);
    check(!m.incapacitated() && m.health().lost() == 30 && m.bag().quantity_of(1001) == 1 &&
              !p.bag().quantity_of(1001),
          "meal treats member and sword changes hands");
}

void campaign_news()
{
    Expedition game;
    auto &state = *game.data.session.campaign;
    state.markets.push_back({100026, 0, 0, 0, 0});
    state.reports = {{100025, 1, 3, 2, 9}};
    auto &trader = *std::ranges::find(game.data.characters, 100024U, &SerializedCharacter::keyid);
    trader.x = 0;
    trader.z = 61;
    trader.patrol = true;
    trader.journey = Journey{
        0, 0, .5F, {{0, 0, 61, 1, false, 100025, false}, {9, 0, 61, 1, false, 100026, true}}};
    auto &buyer = *std::ranges::find(game.data.characters, 100026U, &SerializedCharacter::keyid);
    buyer.x = 9;
    buyer.z = 62;
    auto w = game.start();
    w.update(.1F, {});
    check(!std::ranges::contains(w.campaign()->reports, 100026U, &Report::witness),
          "no news before arrival");
    for (int i = 0; i < 140; ++i)
        w.update(.1F, {});
    auto &reports = w.campaign()->reports;
    auto report = std::ranges::find(reports, 100026U, &Report::witness);
    check(report != reports.end() && report->camp == 3 && report->trust == 1,
          "caravan carries news without multiplying trust");
}

void campaign_delivery()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    check(v.bag().remove(game::grain, 3) && p.bag().add(game::grain, 2), "prepare shortage");
    order(w, SocialAction::Deliver);
    check(p.bag().quantity_of(10) == 2 && v.bag().quantity_of(1) == 15,
          "short delivery stays with player");
    check(p.bag().add(game::grain, 1), "complete load");
    order(w, SocialAction::Deliver);
    order(w, SocialAction::Deliver);
    check(v.bag().quantity_of(10) == 3 && p.bag().quantity_of(1) == 57 &&
              w.campaign()->reports.front().trust == 3,
          "delivery ends shortage and rewards once");
}

void campaign_capacity()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    p.bag() = game::Bag{100};
    check(p.bag().add(game::moneta, 10), "fill bag");
    order(w, SocialAction::Buy, 100025, 1001);
    check(p.bag().quantity_of(1) == 10 && v.bag().quantity_of(1) == 15 &&
              v.bag().quantity_of(1001) == 1,
          "failed purchase leaves goods and money untouched");
}

void campaign_route()
{
    GameWorld w{Save{"runtime/server/saves/01"}, "runtime/server/dialogs/catalog.yaml",
                "runtime/server"};

    auto &buyer = w.character({330});
    auto &trader = w.character({517});
    auto initial = buyer.bag().quantity_of(game::grain.keyid);
    bool loaded = false;
    for (int i = 0; i < 2400 && buyer.bag().quantity_of(game::grain.keyid) <= initial; ++i) {
        w.update(.1F, {});
        loaded |= trader.bag().quantity_of(game::grain.keyid) > 0;
    }
    check(loaded && buyer.bag().quantity_of(game::grain.keyid) > initial &&
              glm::distance(trader.position(), buyer.position()) <= 4,
          "grain reaches Longwind by caravan");
}
} // namespace tests
