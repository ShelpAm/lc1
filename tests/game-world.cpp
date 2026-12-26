#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/dialog-choice.hpp"
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace tests {
static_assert(!std::is_convertible_v<lc1::PlayerId, lc1::CharacterId>);
static_assert(!std::is_invocable_v<decltype(&lc1::Party::command), lc1::Party const &,
                                   lc1::Character const &, lc1::Character &, lc1::CompanionOrder>);

namespace {
void exercise_contracts(lc1::DialogCatalog const &catalog)
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    constexpr CharacterId id{100025};
    constexpr PlayerId player{1};
    for (auto &record : data.characters) {
        if (record.keyid == id.value)
            record.recruitment = Recruitment{ServiceType::Mercenary, 4, 3, 2};
        if (record.keyid == 1) {
            record.renown = 2;
            record.bag.clear();
        }
    }
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.world.seconds_per_hour = 1. / 168;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &leader = world.player(player);
    auto &member = world.character(id);
    auto *party = leader.party();
    auto home = member.party()->keyid();
    auto script = DialogScript::load(fixtures / "dialogs/recruit.yaml");
    Dialog offer{script};
    offer.start(leader, member);
    offer.respond(leader, response_index(offer, "invite"));
    offer.update(2, false, 1);
    check(!std::get<DialogRecruitment>(offer.line("recruit").details.at(0)).affordable &&
              member.party() != party,
          "quote explains insufficient funds before transfer");
    check(leader.bag().add(game::moneta, 7), "prepare signing bonus and first wage");
    offer.clear();
    offer.start(leader, member);
    offer.respond(leader, response_index(offer, "invite"));
    offer.update(2, false, 1);
    auto const quote = std::get<DialogRecruitment>(offer.line("recruit").details.at(0));
    check(quote.terms.signing_bonus == 4 && quote.terms.weekly_wage == 3 && quote.affordable,
          "quote shows both charges");
    offer.respond(leader, response_index(offer, "recruit"));
    check(party->contract(id) && leader.bag().quantity_of(game::moneta.keyid) == 3 &&
              member.companion_order() == CompanionOrder::Follow,
          "signing charges only the bonus and starts service");
    offer.clear();
    world.update(0.5F, {});
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto &payer = world.player(player);
    auto &soldier = world.character(id);
    party = payer.party();
    check(party->contract(id) && party->contract(id)->hours_remaining == 84 &&
              payer.bag().quantity_of(game::moneta.keyid) == 3,
          "save preserves the halfway point without a second signing charge");
    world.update(0.5F, {});
    check(payer.bag().quantity_of(game::moneta.keyid) == 0 && party->contract(id)->arrears() == 0,
          "first full week pays exactly once");
    world.update(2, {});
    check(party->contract(id)->arrears() == 6, "two missed weeks accumulate");
    check(catalog.select(soldier, payer, DialogTrigger::Nearby) == "wages",
          "the unpaid soldier asks the leader for wages");
    check(payer.bag().add(game::moneta, 6), "fund arrears");
    world.update(0, {});
    check(party->contract(id)->arrears() == 0 && payer.bag().quantity_of(game::moneta.keyid) == 0,
          "funds settle existing arrears");
    world.update(3, {});
    check(!party->contract(id) && !party->has_member(id) && soldier.party()->keyid() == home &&
              soldier.party()->has_member(id) && soldier.companion_order() == CompanionOrder::None,
          "three missed weeks return the soldier to the original roster");
    check(payer.bag().add(game::moneta, 4), "fund second hire");
    check(catalog.select(soldier, payer, DialogTrigger::Nearby) != "request_recruitment" &&
              catalog.select(payer, soldier, DialogTrigger::Interaction) == "recruit",
          "eligibility for a manual invitation alone does not trigger unsolicited recruitment");
    auto const &requests = world.dialogs().catalog();
    Dialog request{requests.script(requests.select(soldier, payer, DialogTrigger::Nearby))};
    request.start(soldier, payer);
    request.respond(payer, response_index(request, "accept"));
    check(party->contract(id) && payer.bag().quantity_of(game::moneta.keyid) == 0,
          "a soldier-initiated offer charges the agreed fee");
    request.clear();
    Dialog service{catalog.script(catalog.select(payer, soldier, DialogTrigger::Interaction))};
    service.start(payer, soldier);
    service.respond(payer, response_index(service, "chat"));
    service.update(2, false, 1);
    service.respond(payer, response_index(service, "dismiss"));
    world.update(0, {});
    check(!party->contract(id) && soldier.party()->keyid() == home,
          "dismissal releases a rehired soldier");
}

} // namespace

void service_contracts()
{
    exercise_contracts(lc1::DialogCatalog{fixtures / "dialogs/service-contracts.yaml"});
}

void service_dialog_rules()
{
    exercise_contracts(lc1::DialogCatalog{"runtime/server/dialogs/catalog.yaml"});
}

void independent_interactions()
{
    TestSaveSlot save;
    auto data = lc1::Save{save.directory()}.data();
    data.session.players = {{17, 1}, {29, 100024}};
    for (auto &state : data.characters) {
        if (state.keyid == 100024) {
            state.x = 20;
            state.z = 64;
        }
        if (state.keyid == 100026) {
            state.x = 20;
            state.z = 62;
        }
    }
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    lc1::PlayerId const first{17};
    lc1::PlayerId const second{29};
    world.player(first).bag().add(lc1::game::wood, 1);
    world.player(second).bag().add(lc1::game::wood, 2);
    lc1::PlayerControls interact;
    interact.view.keyboard_enabled = true;
    interact.interact = true;
    world.update(0, {{first, interact}, {second, interact}});
    auto state = lc1::capture_world(world);
    check(state.players.at(first).interaction_target == lc1::CharacterId{100025} &&
              state.players.at(second).interaction_target == lc1::CharacterId{100026},
          "each player targets from their own position and heading");
    check(state.players.at(first).dialog && state.players.at(second).dialog &&
              !state.players.at(first).dialog->responses.empty() &&
              !state.players.at(second).dialog->responses.empty(),
          "parallel conversations expose choices to their own respondents");
    check(state.player(first).bag.quantity_of(lc1::game::wood.keyid) == 1 &&
              state.player(second).bag.quantity_of(lc1::game::wood.keyid) == 2,
          "each observer sees the inventory of their bound character");
    auto const &speaker = state.character(state.players.at(first).dialog->speaker);
    check(speaker.speech && !speaker.speech->dialog_id.empty() &&
              !speaker.speech->node_id.empty() && speaker.speech->choice_id.empty(),
          "HUD and overhead speech share the active speaker's localized line");
    auto const first_choices = state.players.at(first).dialog->responses;
    auto const second_choices = state.players.at(second).dialog->responses;
    world.update(2, {});
    state = lc1::capture_world(world);
    check(state.players.at(first).dialog->responses == first_choices &&
              state.players.at(second).dialog->responses == second_choices,
          "neither human-controlled respondent is answered automatically");
    lc1::PlayerControls respond;
    respond.view.keyboard_enabled = true;
    respond.response_index = 0;
    world.update(0, {{first, respond}});
    state = lc1::capture_world(world);
    auto const &answer = state.character(state.players.at(first).dialog->speaker);
    check(answer.speech && answer.speech->choice_id == first_choices.front(),
          "selected choice ID is published as the new speaker's line");
    check(state.players.at(first).dialog->responses.empty() &&
              state.players.at(second).dialog->responses == second_choices,
          "a response only affects its bound player's conversation");
}

void snapshot_lifetime()
{
    auto const snapshot = [] {
        lc1::GameWorld world{lc1::Save{fixtures / "saves/01"}, dialog_catalog, fixtures};
        auto before = lc1::capture_world(world);
        auto next = lc1::capture_world(world);
        check(before.definitions == next.definitions &&
                  before.characters.front().model == next.characters.front().model,
              "ticks retain immutable model and equipment definitions");
        auto interpolated = lc1::interpolate_world(before, next, 0.5F);
        check(interpolated.definitions == next.definitions &&
                  interpolated.characters.front().model == next.characters.front().model,
              "interpolation retains definitions without copying them");
        auto model = *before.characters.front().model;
        world.load(lc1::Save{fixtures / "saves/01"});
        check(before.definitions != world.definitions() &&
                  before.characters.front().model !=
                      world.characters().front()->shared_model_config(),
              "reload creates definitions without invalidating published snapshots");
        check(before.characters.front().model->path.value() == model.path.value(),
              "old snapshot model survives reload");
        return before;
    }();
    auto const &fighter = snapshot.character(lc1::CharacterId{100024});
    check(fighter.main_hand &&
              snapshot.definitions->weapons.at(*fighter.main_hand).action() ==
                  lc1::WeaponAction::MeleeAttack &&
              snapshot.definitions->equipments.at(fighter.equipment.at(lc1::EquipmentType::Head))
                      .type() == lc1::EquipmentType::Head,
          "equipped slots resolve to owned definitions after world destruction");
    for (auto const &party : snapshot.parties) {
        if (party.leader())
            check(!snapshot.character(*party.leader()).name.empty(),
                  "copied party leaders resolve after the simulation world is destroyed");
        for (auto id : party.members())
            check(party.has_member(id) && !snapshot.character(id).name.empty(),
                  "copied party members resolve without simulation pointers");
        for (auto id : party.captives())
            check(party.has_captive(id) && !party.has_member(id) &&
                      !snapshot.character(id).name.empty(),
                  "copied parties preserve captive membership semantics");
    }
}

void dormant_roster()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    // Place the sleeper at the end of a page. Inserting a lower ID below
    // moves it to the next page, while the first snapshot is still in use.
    for (unsigned n = 0; world.characters().size() + 1 < WorldSnapshot::Remote::page_size; ++n)
        world.spawn_npc(
            3, {.keyid = 110000 + n, .name = "Villager"},
            {.position = {-320.F + float(n % 10) * 6.F, 0, -320.F + float(n / 10) * 6.F}});
    constexpr CharacterId sleeper{200001}, neighbour{200002};
    auto &actor = world.spawn_npc(3, {.keyid = sleeper.value, .name = "Sleeper"},
                                  {.position = {-620, 0, -600}});
    world.spawn_npc(3, {.keyid = neighbour.value, .name = "Neighbour"},
                    {.position = {-580, 0, -600}});
    auto frame = world.initial_snapshot();
    check(frame.character_count() == world.characters().size() &&
              frame.character(sleeper).pose.position() == actor.position() &&
              frame.player(PlayerId{1}).keyid == world.player(PlayerId{1}).id().value,
          "the initial presentation is complete before the first input");
    auto tick = [&] {
        world.update(.05F, {});
        frame = capture_world(world, 1, &frame);
    };
    for (int i = 0; i < 4; ++i)
        tick();
    auto const before = frame;
    tick();
    check(world.scheduled_count() + 2 <= frame.character_count() &&
              &before.character(sleeper) == &frame.character(sleeper),
          "isolated residents stay addressable without periodic simulation visits");
    check(before.party_markers == frame.party_markers,
          "stationary parties share their map summary");
    check(actor.bag().add(game::grain, 1), "a sleeping resident receives grain");
    tick();
    check(frame.character(sleeper).bag.quantity_of(game::grain.keyid) == 1 &&
              before.character(sleeper).bag.quantity_of(game::grain.keyid) == 0,
          "a bag change publishes a new record without modifying earlier snapshots");
    tick();
    actor.take_damage(2);
    tick();
    check(frame.character(sleeper).health == before.character(sleeper).health - 2,
          "damage wakes an isolated actor immediately");
    auto const retained = frame;
    auto const previous_count = frame.character_count();
    auto &extra =
        world.spawn_npc(3, {.keyid = 20000, .name = "Newcomer"}, {.position = {-540, 0, -600}});
    auto const id = extra.id();
    tick();
    check(frame.character_at(WorldSnapshot::Remote::page_size).keyid == sleeper.value &&
              retained.character_at(WorldSnapshot::Remote::page_size - 1).keyid == sleeper.value,
          "a resident crossing a page boundary retains the same ID in both snapshots");
    check(frame.character_count() == previous_count + 1 && !retained.party(3).has_member(id) &&
              frame.party(3).has_member(id) && retained.party_markers != frame.party_markers,
          "inserting an earlier ID changes the new roster and map only");
    for (std::size_t i = 0; i < frame.character_count(); ++i)
        check(frame.character_at(i).keyid == world.characters()[i]->id().value,
              "control picker rows remain in ID order");
    check(world.remove_npc(id), "remove the added actor");
    tick();
    check(frame.character_count() == previous_count && !frame.party(3).has_member(id),
          "removing a resident rebuilds roster slots");
    for (int i = 0; i < 8; ++i)
        tick();
    Save::write(slot.directory(), world.snapshot());
    auto restored = Save{slot.directory()};
    check(restored.characters().size() == previous_count &&
              restored.characters().at(sleeper.value).health_lost.value() == 2 &&
              std::ranges::any_of(restored.characters().at(sleeper.value).bag,
                                  [](auto const &stack) {
                                      return stack.keyid == game::grain.keyid &&
                                             stack.quantity == 1;
                                  }),
          "a complete save includes the distant actor, injury and grain");
    auto const skipped = frame;
    world.character(neighbour).take_damage(3);
    for (int i = 0; i < 12; ++i)
        world.update(.05F, {});
    frame = capture_world(world, 1, &skipped);
    check(frame.character(neighbour).health == skipped.character(neighbour).health - 3,
          "a skipped publication cannot lose a change to an actor that slept again");
    check(world.transfer_control(PlayerId{1}, sleeper),
          "take control of a distant sleeping resident");
    tick();
    check(frame.player(PlayerId{1}).keyid == sleeper.value &&
              std::ranges::find(frame.characters, neighbour.value, &CharacterSnapshot::keyid) !=
                  frame.characters.end(),
          "a control transfer wakes the destination and nearby sleepers before publishing");
}

void remote_population()
{
    using namespace lc1;
    TestSaveSlot save;
    auto data = Save{save.directory()}.data();
    data.session.players.clear();
    data.session.example = 0;
    Save::write(save.directory(), data);
    SimulationSettings settings{};
    settings.world.tick_rate = 20;
    GameWorld world{Save{save.directory()}, dialog_catalog, fixtures, {}, settings};

    class Walker final : public CharacterController {
      public:
        bool allows_coarse_update() const override { return true; }

        CharacterIntent decide(float dt) override
        {
            elapsed += dt;
            return {.move = {1, 0}};
        }

        float elapsed = 0;
    } walker;

    auto &actor = world.spawn_npc(3, {.keyid = 90423, .name = "Traveller", .base_walk_speed = 1.F},
                                  {.position = {0, 0, 32}});
    auto const id = actor.id();
    RestoreCharacterController restore{actor, actor.controller()};
    actor.set_controller(&walker);
    auto const first = capture_world(world);
    auto frame = first;
    bool shared = false;
    for (int i = 0; i < 40; ++i) {
        world.update(.05F, {});
        auto next = capture_world(world, 1, &frame);
        check(next.character_count() == world.characters().size() &&
                  next.character(id).pose.position() == actor.position(),
              "every distant traveller remains addressable at its latest authoritative position");
        shared |= &frame.character(id) == &next.character(id);
        frame = std::move(next);
    }
    check(shared && walker.elapsed > 1 && walker.elapsed <= 2.001F &&
              std::abs(actor.position().x - walker.elapsed) < .01F,
          "remote walking consumes elapsed time and shares unchanged snapshots");
    check(first.character(id).pose.position().x == 0, "earlier snapshots remain immutable");
    actor.take_damage(1);
    world.update(.05F, {});
    auto const hit = capture_world(world, 1, &frame);
    check(hit.character(id).health == actor.health().current() &&
              frame.character(id).health > actor.health().current(),
          "a hit immediately wakes a distant character");
    auto const saved = world.snapshot();
    auto const found = std::ranges::find(saved.characters, id.value, &SerializedCharacter::keyid);
    check(found != saved.characters.end() && found->x == actor.position().x,
          "world saves retain remote positions");
}

void caravan_events()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.players.clear();
    data.session.example = 0;
    constexpr CharacterId captain{100024}, guard{100025}, vendor{100026};
    auto record = [&](CharacterId id) -> SerializedCharacter & {
        auto &c = *std::ranges::find(data.characters, id.value, &SerializedCharacter::keyid);
        c.x = 0;
        c.z = 32;
        c.y = 0;
        c.main_hand = 0;
        c.base_walk_speed = 1.F;
        c.companion_order = CompanionOrder::None;
        return c;
    };
    auto &trader = record(captain);
    trader.patrol = true;
    trader.bag = {{game::moneta.keyid, 10}};
    trader.journey = Journey{
        1,
        0,
        .2F,
        {{0, 0, 32, 1, false, vendor.value, true}, {6, 0, 32, 6, false, vendor.value, false}}};
    auto &escort = record(guard);
    escort.x = -2;
    escort.companion_order = CompanionOrder::Follow;
    auto &seller = record(vendor);
    seller.x = 3;
    seller.z = 34;
    seller.bag = {{game::grain.keyid, 3}};
    Save::write(slot.directory(), data);
    SimulationSettings settings{};
    settings.world.tick_rate = 20;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto const tick = [&](int n) {
        for (int i = 0; i < n; ++i)
            world.update(.05F, {});
    };
    auto const x = [&](CharacterId id) { return world.character(id).position().x; };
    auto const qty = [&](CharacterId id, auto const &goods) {
        return world.character(id).bag().quantity_of(goods.keyid);
    };
    tick(52);
    check(x(captain) > 1 && std::abs(x(captain) - x(guard) - 2) < .02F,
          "a distant escort shares the actual advance of its guide");
    auto &party = *world.character(captain).party();
    party.command(world.character(captain), world.character(guard), CompanionOrder::Wait);
    tick(5);
    auto const stopped = x(guard);
    tick(20);
    check(std::abs(x(guard) - stopped) < .01F && x(captain) > stopped + 2,
          "detached escort waits independently");
    party.command(world.character(captain), world.character(guard), CompanionOrder::Follow);
    tick(95);
    check(x(guard) > stopped && qty(captain, game::grain) == 1 && qty(vendor, game::grain) == 2 &&
              qty(captain, game::moneta) == 8 && qty(vendor, game::moneta) == 2,
          "rejoining keeps membership and a market arrival exchanges goods and money exactly once");
    auto const saved = world.snapshot();
    auto const &progress =
        std::ranges::find(saved.characters, captain.value, &SerializedCharacter::keyid)
            ->journey.value();
    check(progress && progress->target == 1 && progress->wait_remaining > 0,
          "a market stop preserves the remaining wait");
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
    tick(40);
    check(qty(captain, game::grain) == 1 && qty(vendor, game::moneta) == 2 && x(captain) > 5.7F,
          "restoring a stop cannot settle the purchase twice");
    tick(110);
    check(x(captain) < 5 && world.character(guard).companion_order() == CompanionOrder::Follow,
          "the caravan resumes its return journey");
    // An ambient conversation can pause the return leg.
    for (int i = 0; i < 400 && qty(captain, game::grain) > 0; ++i)
        tick(1);
    check(qty(captain, game::grain) == 0 && qty(vendor, game::grain) == 3 &&
              qty(captain, game::moneta) == 10 && qty(vendor, game::moneta) == 0,
          "selling on return conserves the total stock and money");
}

void blocked_waypoint_approach()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &walker = *std::ranges::find(data.characters, 100024U, &SerializedCharacter::keyid);
    auto &bystander = *std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid);
    walker.x = bystander.x = 0;
    walker.y = bystander.y = 0;
    walker.z = 48;
    bystander.z = 52;
    walker.patrol = true;
    walker.journey =
        Journey{1, 0, .4F, {{0, 0, 48, 0, false, 0, false}, {0, 0, 56, 2, false, 0, false}}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &person = world.character({walker.keyid});
    auto const &other = world.character({bystander.keyid});
    for (int i = 0; i < 240; ++i) {
        world.update(.05F, {});
        check(glm::distance(person.position(), other.position()) + .001F >=
                  person.half_width() + other.half_width(),
              "the traveller cannot pass through a bystander");
        if (glm::distance(person.position(), glm::vec3{0, 0, 56}) <= .4F)
            return;
    }
    check(false, "a traveller must walk around a bystander to reach the next waypoint");
}

void dynamic_npc_roster()
{
    using namespace lc1;
    TestSaveSlot save;
    GameWorld world{Save{save.directory()}, dialog_catalog, fixtures};
    auto const &player = world.player(PlayerId{1});
    auto config = copy_character_init(player);
    config.keyid = 123456;
    config.name = "New NPC";
    config.equipment.erase(EquipmentType::Head);
    auto const party_id = config.party->keyid();
    auto const pose = player.transform();
    auto const id = world.spawn_npc(party_id, config, pose).id();
    auto const &helmet = game::iron_helmet;
    EquipmentRequest const pending{id, helmet.keyid, true};
    world.update(0, {});
    auto const spawned = capture_world(world);
    check(spawned.character(id).name == "New NPC" && world.parties().at(party_id).has_member(id),
          "spawn registers both the NPC and its party membership");
    Save::write(save.directory(), world.snapshot());
    GameWorld restored{Save{save.directory()}, dialog_catalog, fixtures};
    check(restored.character(id).name() == "New NPC", "spawn persists through a save");
    check(!world.remove_npc(player.id()) && world.remove_npc(id) && !world.remove_npc(id),
          "only the existing non-leader NPC can be removed");
    check(!world.parties().at(party_id).has_member(id) &&
              spawned.characters.size() == world.characters().size() + 1,
          "removal clears membership and preserves the published snapshot");
    bool rejected = false;
    try {
        world.spawn_npc(party_id, config, pose);
    }
    catch (Error const &) {
        rejected = true;
    }
    check(rejected && !world.parties().at(party_id).has_member(id),
          "a removed character ID stays retired for the current world");

    --config.keyid;
    auto next_pose = pose;
    next_pose.position.x += 0.5F;
    auto &next = world.spawn_npc(party_id, std::move(config), next_pose);
    check(next.bag().add(helmet, 1), "give the replacement NPC a helmet");
    world.update(0, {}, {{PlayerId{1}, pending}});
    check(!next.loadout().slots().contains(EquipmentType::Head) &&
              next.bag().quantity_of(helmet.keyid) == 1,
          "an equipment request for a departed NPC cannot change its replacement");
    auto const frame = interpolate_world(spawned, capture_world(world), 0.5F);
    check(frame.character(next.id()).pose.position() == next.position() &&
              !frame.party(party_id).has_member(id),
          "between ticks the new NPC appears at its own position");

    Save::write(save.directory(), world.snapshot());
    world.load(Save{save.directory()});
    auto after_load = copy_character_init(world.player(PlayerId{1}));
    after_load.keyid = id.value;
    check(world.spawn_npc(party_id, std::move(after_load), pose).id() == id,
          "loading starts a new world lifetime for IDs absent from the save");
}

void player_party_membership()
{
    TestSaveSlot save;
    auto data = lc1::Save{save.directory()}.data();
    data.session.players = {{17, 1}, {29, 100025}};
    std::ranges::find(data.characters, 100025U, &lc1::SerializedCharacter::keyid)->recruitment =
        lc1::Recruitment{};
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto &leader = world.player(lc1::PlayerId{17});
    auto &member = world.player(lc1::PlayerId{29});
    auto *controller = member.controller();
    auto *party = leader.party();
    check(party->can_recruit(leader, member),
          "a human-controlled ordinary member can join another party");
    auto const snapshot_before = lc1::capture_world(world);
    auto const &old_party = snapshot_before.party(party->keyid());
    check(old_party.leader() == leader.id() && !old_party.has_member(leader.id()) &&
              !old_party.has_member(member.id()),
          "shared Party queries distinguish the leader from ordinary members");
    check(!snapshot_before.can_manage_equipment(
              lc1::PlayerId{17}, snapshot_before.character(lc1::CharacterId{100026})),
          "a player cannot manage equipment in another party");
    party->recruit(leader, member);
    check(member.party() == party && member.controller() == controller &&
              !party->contract(member.id()) &&
              member.companion_order() == lc1::CompanionOrder::None &&
              !party->can_command(leader, member),
          "recruitment preserves human control and does not offer AI orders");
    auto const snapshot_after = lc1::capture_world(world);
    auto const &member_view = snapshot_after.player(lc1::PlayerId{29});
    check(party->has_member(member.id()) &&
              snapshot_after.party(member_view.party_id).has_member(member.id()) &&
              !old_party.has_member(member.id()),
          "snapshot parties use the same ID queries but own independent rosters");
    check(&world.character(member.id()) == &member &&
              snapshot_after.character(member.id()).keyid == member.id().value,
          "the same CharacterId resolves in the simulation and in its snapshot");
    using lc1::CharacterId;
    using lc1::EquipmentType;
    using lc1::PlayerId;
    auto &npc = world.character(CharacterId{2});
    auto const &helmet = lc1::game::iron_helmet;
    check(
        snapshot_after.can_manage_equipment(PlayerId{17}, snapshot_after.character(npc.id())) &&
            !snapshot_after.can_manage_equipment(PlayerId{17}, member_view) &&
            snapshot_after.can_manage_equipment(PlayerId{29}, member_view) &&
            !snapshot_after.can_manage_equipment(PlayerId{29}, snapshot_after.character(npc.id())),
        "ordinary NPCs answer to their leader and each player controls their own slots");
    check(member.bag().add(helmet, 1) && npc.bag().add(helmet, 1),
          "give each target its own helmet");
    world.update(0, {},
                 {{PlayerId{17}, {member.id(), helmet.keyid, true}},
                  {PlayerId{17}, {npc.id(), helmet.keyid, true}}});
    check(!member.loadout().slots().contains(EquipmentType::Head) &&
              npc.loadout().slots().at(EquipmentType::Head)->keyid() == helmet.keyid,
          "the same leader request equips an NPC and leaves the other player's bag alone");
    world.update(0, {}, {{PlayerId{29}, {member.id(), helmet.keyid, true}}});
    check(member.loadout().slots().at(EquipmentType::Head)->keyid() == helmet.keyid &&
              !member.bag().quantity_of(helmet.keyid),
          "the player can equip their own helmet");
    auto const before = member.position();
    lc1::PlayerControls controls;
    controls.view.keyboard_enabled = true;
    controls.movement = {1, 0};
    world.update(0.1F, {{lc1::PlayerId{29}, controls}});
    check(member.position().x > before.x, "recruited players continue consuming their own input");
    lc1::Save::write(save.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(restored.player(lc1::PlayerId{17}).party() ==
                  restored.player(lc1::PlayerId{29}).party() &&
              !restored.player(lc1::PlayerId{29}).ai_controller(),
          "save restore preserves multiple human members in a party");
    leader.take_damage(leader.health().maximum());
    auto const after_death = lc1::capture_world(world);
    check(!after_death.can_manage_equipment(PlayerId{17}, after_death.character(npc.id())),
          "a dead leader cannot manage a living NPC's equipment");
    world.update(0, {}, {{PlayerId{17}, {npc.id(), helmet.keyid, false}}});
    check(npc.loadout().slots().contains(EquipmentType::Head),
          "the simulation rechecks the leader's state when an older request arrives");
}

void world_and_save()
{
    TestSaveSlot save;
    // Save is destroyed immediately after construction. The world retains no borrow to it.
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(world.characters().size() == 7, "headless world builds the entire fixture");
    check(std::ranges::is_sorted(world.characters(), {},
                                 [](auto const *character) { return character->id().value; }),
          "runtime roster has stable identity order");
    check(world.player(lc1::PlayerId{1}).party()->leader() == world.player(lc1::PlayerId{1}).id(),
          "membership is linked");
    check(find(world, 100025).loadout().slots().size() == 1,
          "equipment links survive world assembly");

    check(world.player(lc1::PlayerId{1}).bag().total_weight() == 0,
          "a plain world has no implicit demonstration supplies");
    world.player(lc1::PlayerId{1}).bag() = lc1::game::Bag{16000};
    check(world.player(lc1::PlayerId{1}).bag().add(lc1::game::wood, 3), "test supplies fit");
    update_world(world, 0, {.interact = true});
    check(world.player(lc1::PlayerId{1}).bag().quantity_of(lc1::game::wood.keyid) == 3 &&
              world.player(lc1::PlayerId{1}).bag().total_weight() == 3000,
          "zero-time updates do not produce resources");
    check(world.interaction_target(lc1::PlayerId{1}) == &find(world, 100025),
          "facing selects the nearby NPC");
    check(world.dialogs().dialog_id(world.player(lc1::PlayerId{1})) == "recruit",
          "world starts recruitment");
    update_world(world, 0, {.response_index = 0});
    update_world(world, 10, {});
    check(world.dialogs().find(world.player(lc1::PlayerId{1}))->current_node_id() == "offer",
          "conversation consumes the full elapsed time of a long frame");
    update_world(world, 0, {.response_index = 0});
    check(find(world, 100025).party() == world.player(lc1::PlayerId{1}).party(),
          "dialog action transfers both sides of membership");
    check(find(world, 100025).companion_order() == lc1::CompanionOrder::Follow,
          "recruited character follows the leader");
    update_world(world, 0, {.interact = true});
    check(!world.dialogs().find(world.player(lc1::PlayerId{1})),
          "player can interrupt a conversation");
    world.player(lc1::PlayerId{1}).move(world.continent(), {10, 0, 0});
    auto const before = find(world, 100025).position();
    update_world(world, 0.1F, {});
    check(glm::distance(find(world, 100025).position(), world.player(lc1::PlayerId{1}).position()) <
              glm::distance(before, world.player(lc1::PlayerId{1}).position()),
          "follower uses updated leader pose");
    world.player(lc1::PlayerId{1}).set_body_yaw(40);
    world.player(lc1::PlayerId{1}).set_look_angles(20, 10);
    lc1::Save::write(save.directory(), world.snapshot());
    lc1::GameWorld restored{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(restored.player(lc1::PlayerId{1}).bag().quantity_of(lc1::game::wood.keyid) == 3 &&
              restored.player(lc1::PlayerId{1}).bag().total_weight() == 3000 &&
              restored.player(lc1::PlayerId{1}).bag().max_weight() == 16000,
          "save restores actual inventory without per-frame production");
    check(restored.player(lc1::PlayerId{1}).position() == world.player(lc1::PlayerId{1}).position(),
          "save restores position");
    check(restored.player(lc1::PlayerId{1}).body_yaw() == 40 &&
              restored.player(lc1::PlayerId{1}).look_yaw() == 20 &&
              restored.player(lc1::PlayerId{1}).look_pitch() == 10,
          "save restores body and look angles");
    check(find(restored, 100025).party() == restored.player(lc1::PlayerId{1}).party() &&
              find(restored, 100025).companion_order() == lc1::CompanionOrder::Follow,
          "save restores recruitment and companion commands");
    check(!restored.dialogs().find(restored.player(lc1::PlayerId{1})),
          "active dialogue is intentionally transient");

    for (auto elapsed : {-1.0F, std::numeric_limits<float>::quiet_NaN()}) {
        bool rejected = false;
        try {
            update_world(restored, elapsed, {});
        }
        catch (lc1::Error const &) {
            rejected = true;
        }
        check(rejected, "world rejects invalid simulation time");
    }
}

void reload_world()
{
    TestSaveSlot save;
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    auto const initial_position = world.player(lc1::PlayerId{1}).position();
    TestInteraction interact{.interact = true};
    update_world(world, 0, interact);
    check(world.dialogs().find(world.player(lc1::PlayerId{1})),
          "reload begins with an active conversation");
    world.player(lc1::PlayerId{1}).move(world.continent(), {10, 0, 0});
    world.player(lc1::PlayerId{1}).set_look_angles(20, 10);

    for (int i = 0; i < 2; ++i) {
        world.load(lc1::Save{save.directory()});
        check(world.characters().size() == 7, "reload replaces rather than appends the roster");
        check(world.player(lc1::PlayerId{1}).position() == initial_position &&
                  world.player(lc1::PlayerId{1}).look_yaw() == 0,
              "reload discards the old character state");
        check(!world.interaction_target(lc1::PlayerId{1}) &&
                  !world.dialogs().find(world.player(lc1::PlayerId{1})),
              "reload clears interactions and active conversations");
        check(world.player(lc1::PlayerId{1}).party()->leader() ==
                  world.player(lc1::PlayerId{1}).id(),
              "reload relinks party membership");
        update_world(world, 0, interact);
        check(world.dialogs().dialog_id(world.player(lc1::PlayerId{1})) == "recruit",
              "reloaded interactions borrow the live dialog system");
    }

    auto data = lc1::Save{save.directory()}.data();
    auto alternate = data;
    alternate.continent = {"prototype", 1};
    lc1::Save::write(save.directory(), alternate);
    bool rejected = false;
    try {
        world.load(lc1::Save{save.directory()});
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected && world.player(lc1::PlayerId{1}).position() == initial_position,
          "changing continent is rejected without clearing the existing world");
    check(world.snapshot().continent == data.continent,
          "world snapshots retain the actual continent identity");
    data.session.players.front().character = 100025;
    data.session.example = 0;
    lc1::Save::write(save.directory(), data);
    world.load(lc1::Save{save.directory()});
    check(world.player(lc1::PlayerId{1}).id().value == 100025, "reload changes player identity");
    check(world.snapshot().session.example == 0, "reload clears the previous example identity");
    update_world(world, 0.1F, {});
}
} // namespace tests
