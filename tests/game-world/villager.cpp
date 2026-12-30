#include "cases.hpp"
#include "game-world/fixture.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/dialog-choice.hpp"
#include <bitset>
#include <cmath>
#include <format>
#include <fstream>
#include <optional>
#include <string_view>
#include <utility>

namespace tests {
void village_residents()
{
    TestSaveSlot slot;
    auto data = lc1::Save{slot.directory()}.data();
    auto const continent = lc1::demo::make_continent(data.continent, fixtures);
    data.parties.push_back(
        {.keyid = 4, .faction = 1, .leader = 6, .members = {7, 8, 9}, .captives = {}});
    auto const seed = data.characters.front();
    for (std::uint32_t id = 6; id <= 9; ++id) {
        auto record = seed;
        record.keyid = id;
        record.party = 4;
        record.model = lc1::ModelConfig{};
        auto const route = std::format("resident_{}", id);
        auto const position = lc1::demo::ambient_route(continent, route).front().position;
        record.x = position.x;
        record.y = position.y;
        record.z = position.z;
        record.patrol = true;
        if (id == 9)
            record.body = lc1::CharacterBody{.half_width = 2,
                                             .height = 12,
                                             .eye_height = 11,
                                             .step_height = 0.35F,
                                             .ground_snap_distance = 0.35F};
        data.characters.push_back(record);
        data.characters.back().patrol_route = route;
    }
    lc1::Save::write(slot.directory(), data);
    lc1::GameWorld world{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
    check(world.character(lc1::CharacterId{9}).body().height == 12 &&
              world.character(lc1::CharacterId{9}).half_width() == 2,
          "authored giant body reaches gameplay collision dimensions");
    check(world.player(lc1::PlayerId{1}).body().height == 1.8F,
          "records without body settings retain standard proportions");
    world.character(lc1::CharacterId{8}).ai_controller()->set_order(lc1::CompanionOrder::None);
    lc1::Save::write(slot.directory(), world.snapshot());
    lc1::Save const saved{slot.directory()};
    world.load(saved);
    auto const &body = world.character(lc1::CharacterId{9}).body();
    check(body.height == 12 && body.half_width == 2 && body.eye_height == 11 &&
              body.step_height == 0.35F && body.ground_snap_distance == 0.35F,
          "giant body survives snapshot and seven-file save reload");
    for (std::uint32_t id = 6; id <= 9; ++id) {
        auto const &resident = world.character(lc1::CharacterId{id});
        auto const &state = saved.characters().at(id);
        check(glm::distance(resident.position(), glm::vec3{state.x, state.y, state.z}) < 0.01F,
              "village residents retain saved positions");
        check(resident.ai_controller()->patrolling() == (id != 8),
              "reload resumes individual patrols and preserves a stopped villager");
    }
}

void daily_routine()
{
    TestSaveSlot slot;
    auto data = lc1::Save{slot.directory()}.data();
    auto const map = lc1::Continent::load(data.continent, fixtures);
    auto const &routine = map.routines().at("daily_200");
    auto worker = data.characters.front();
    worker.keyid = 200;
    worker.base_walk_speed = 4.6F;
    worker.party = 40;
    worker.model = lc1::ModelConfig{};
    worker.patrol = true;
    worker.patrol_route = "daily_200";
    worker.x = routine.home.x;
    worker.y = 0;
    worker.z = routine.home.y;
    data.characters.push_back(worker);
    data.parties.push_back(
        {.keyid = 40, .faction = 1, .leader = 200, .members = {}, .captives = {}});
    lc1::Save::write(slot.directory(), data);
    lc1::SimulationSettings settings;
    settings.villager = {.meal_start = 4, .meal_end = 6.5, .market_start = 9, .return_home = 12};
    lc1::GameWorld world{lc1::Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto visit = [&](double hour, glm::vec2 destination) {
        world.set_local_hour(hour);
        auto const &resident = world.character(lc1::CharacterId{200});
        for (int i = 0; i < 600; ++i) {
            world.update(1.F / 60, {});
            auto const p = resident.position();
            if (glm::distance(glm::vec2{p.x, p.z}, destination) < 0.5F)
                return;
        }
        check(false, "resident reaches the scheduled stop on foot");
    };
    visit(routine.start + 1, routine.work);
    visit(routine.start + 4.5, routine.rest);
    lc1::Save::write(slot.directory(), world.snapshot());
    world.load(lc1::Save{slot.directory()});
    visit(routine.start + 9.5, routine.exchange);
    visit(routine.start + 13, routine.home);
}

void house_patrol_save()
{
    TestSaveSlot save;
    auto data = lc1::Save{save.directory()}.data();
    data.continent = {"prototype", 1};
    auto const example = data.session.example;
    for (auto &state : data.characters) {
        if (state.keyid != example)
            continue;
        state.base_walk_speed = 1.6F;
        state.x = 36;
        state.y = 7.8F;
        state.z = 23;
        state.patrol = true;
    }
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, dialog_catalog, fixtures};
    check(find(world, example).position().y == 7.8F,
          "house patrol restores the saved floor without teleporting");
    bool descended = false;
    bool climbed_again = false;
    for (int frame = 0; frame < 60 * 160; ++frame) {
        update_world(world, 1.0F / 60.0F, {});
        auto const height = find(world, example).position().y;
        descended |= height < 0.7F;
        climbed_again |= descended && height > 7.7F;
    }
    check(descended && climbed_again,
          "world restores a multi-floor patrol and completes its return route");
    auto snapshot = world.snapshot();
    check(std::ranges::find(snapshot.characters, example, &lc1::SerializedCharacter::keyid)->patrol,
          "house patrol retains the existing save patrol flag");
}

void villager_activity(std::filesystem::path const &runtime,
                       std::filesystem::path const &save_template)
{
    using lc1::CharacterAnimation;
    constexpr lc1::CharacterId villager_id{12};
    TestSaveSlot save;
    // Exercise the shipped patrol at full tick rate without simulating the entire population.
    lc1::Save const seed{save_template};
    auto const &resident = seed.characters().at(villager_id.value);
    auto const &route_name = resident.patrol_route.value();
    auto data = seed.data();
    data.session = {};
    data.characters = {resident};
    data.parties = {{.keyid = resident.party,
                     .faction = seed.parties().at(resident.party).faction,
                     .leader = resident.keyid,
                     .members = {},
                     .captives = {}}};
    lc1::Save::write(save.directory(), data);
    lc1::GameWorld world{lc1::Save{save.directory()}, runtime / "server/dialogs/catalog.yaml",
                         runtime / "server"};
    auto &villager = world.character(villager_id);
    auto const spawn = villager.position();
    auto const model = lc1::load_configured_model(villager.model_config(),
                                                  runtime / "client/assets", villager.body());
    auto const &profile = villager.animation_motion();
    check(profile.has_value(), "villager loads its motion profile");
    auto const motion = *profile;
    // A cosmetic swap must not change the profile, including after a save round trip.
    {
        auto copy = world.snapshot();
        auto &record = *std::ranges::find(copy.characters, villager_id.value,
                                          &lc1::SerializedCharacter::keyid);
        record.model = lc1::ModelConfig{};
        record.model.value().path = "missing.glb";
        record.model.value().animation_bindings.value()["Attack"] = "Other";
        TestSaveSlot reskinned;
        lc1::Save::write(reskinned.directory(), copy);
        lc1::GameWorld other{lc1::Save{reskinned.directory()},
                             runtime / "server/dialogs/catalog.yaml", runtime / "server"};
        auto &actor = other.character(villager_id);
        check(actor.animation_motion() && actor.animation_motion()->id == motion.id &&
                  actor.model_config().animation_name(CharacterAnimation::Attack) == "Other",
              "model bindings remain independent of the saved gameplay profile");
        lc1::Character reference{
            world.continent(), {.position = spawn}, copy_character_init(villager)};
        actor.set_body_yaw(reference.body_yaw());
        lc1::CharacterIntent walk{.move = {0, -1}};
        for (int i = 0; i < 90; ++i) {
            apply_character_intent(actor, 1.F / 60, other.continent(), walk);
            apply_character_intent(reference, 1.F / 60, world.continent(), walk);
        }
        check(glm::distance(actor.position(), reference.position()) < .0001F &&
                  glm::distance(actor.position(), spawn) > .01F,
              "changing only the model leaves motion unchanged");
    }
    constexpr auto action_count = static_cast<std::size_t>(CharacterAnimation::Action);
    std::bitset<action_count> seen;
    for (std::size_t slot = 0; slot < seen.size(); ++slot) {
        auto const action = static_cast<CharacterAnimation>(slot);
        auto const name = villager.model_config().animation_name(action);
        auto const index = model.definition().find_animation(name);
        check(index && model.definition().animations()[*index].duration() > 0 &&
                  motion[action].duration > 0,
              name);
    }
    auto const record = [&](lc1::Character const &character) {
        auto const animation = character.timed_animation();
        check(animation.has_value(), "villager publishes its animation clock");
        seen.set(static_cast<std::size_t>(animation->clip));
    };
    // Follow the authored route even when the save resumes between waypoints.
    auto const route = lc1::demo::ambient_route(world.continent(), route_name);
    auto const closest_stop = [&] {
        return std::ranges::min_element(route, {}, [&](auto const &point) {
            return glm::distance(villager.position(), point.position);
        });
    };
    auto const start = closest_stop();
    // Keep the original return tolerance, measured from the waypoint rather than a mid-route save.
    constexpr float return_tolerance = 1.5F;
    std::optional<glm::vec3> saved_position;
    bool returned = false;
    for (int tick = 0; tick < 60 * 100; ++tick) {
        world.update(1.0F / 60, {});
        record(villager);
        check(villager.melee().sequence() == 0, "patrolling villager never swings at itself");
        if (villager.moving())
            continue;
        auto const stop = closest_stop();
        if (stop != start && !saved_position) {
            // Save away from spawn so a reload that resets the NPC cannot pass.
            saved_position = villager.position();
            lc1::Save::write(save.directory(), world.snapshot());
        }
        else if (stop == start && saved_position &&
                 glm::distance(villager.position(), start->position) < return_tolerance) {
            returned = true;
            break;
        }
    }
    check(returned, "patrol visits another stop and comes back to its starting waypoint");
    if (std::ranges::any_of(route, [](auto const &point) { return point.wait_seconds > 0; }))
        check(seen.test(static_cast<std::size_t>(CharacterAnimation::Idle)),
              "a waiting villager plays the idle animation");
    if (std::ranges::any_of(route, &lc1::Waypoint::sprint))
        check(seen.test(static_cast<std::size_t>(CharacterAnimation::Sprint)),
              "a sprint leg requests the sprint animation");
    if (!std::ranges::all_of(route, &lc1::Waypoint::sprint))
        check(seen.test(static_cast<std::size_t>(CharacterAnimation::WalkStart)) &&
                  seen.test(static_cast<std::size_t>(CharacterAnimation::Walk)),
              "a walking leg starts walking and reaches the walk cycle");
    world.load(lc1::Save{save.directory()});
    check(glm::distance(world.character(villager_id).position(), *saved_position) < 0.001F,
          "villager save restores position");

    auto const exercise = [&](auto run) {
        lc1::Character character{world.continent(),
                                 {.position = spawn},
                                 copy_character_init(world.character(villager_id))};
        auto const tick = [&](float seconds, lc1::CharacterIntent const &intent) {
            for (int frame = 0; frame < static_cast<int>(std::round(seconds * 120)); ++frame) {
                apply_character_intent(character, 1.0F / 120, world.continent(), intent);
                record(character);
            }
        };
        run(character, tick);
    };
    lc1::CharacterIntent forward{};
    forward.move = {0, -1};
    forward.face_movement = true;
    auto sprint = forward;
    sprint.gait = lc1::Gait::Sprint;
    auto run = forward;
    run.gait = lc1::Gait::Run;
    auto distance = [&](auto intent) {
        float result{};
        exercise([&](auto &character, auto tick) {
            tick(1.5F, intent);
            result = glm::distance(spawn, character.position());
        });
        return result;
    };
    auto const running = distance(run);
    check(distance(forward) < running && running < distance(sprint),
          "animation motion distinguishes Walk, Run and Sprint");
    exercise([&](auto &, auto tick) {
        tick(1.3F, forward);
        tick(1, {});
        tick(2.05F, forward);
        tick(1, {});
        tick(1.6F, forward);
        tick(1.2F, sprint);
        tick(1.2F, forward);
    });
    for (float const turn : {-1.0F, 1.0F}) {
        exercise([&](auto &character, auto tick) {
            lc1::CharacterIntent facing{};
            facing.body_direction = glm::vec3{-turn, 0, 0};
            auto const before = character.position();
            tick(1, facing);
            check(std::abs(character.body_yaw() - turn * 90) < 0.001F &&
                      character.position() == before,
                  "in-place turn changes world yaw while keeping feet near the starting point");
            character.set_body_yaw(0);
            facing.body_direction = glm::vec3{-turn * 0.001F, 0, 1};
            tick(1.6F, facing);
        });
        for (bool const running : {false, true}) {
            exercise([&](auto &, auto tick) {
                tick(running ? 0.85F : 1.45F, running ? sprint : forward);
                auto angled = running ? sprint : forward;
                angled.move = {-turn, -1};
                tick(2, angled);
            });
        }
        exercise([&](auto &, auto tick) {
            tick(turn > 0 ? 0.9F : 1.2F, sprint);
            tick(1.2F, {});
        });
    }
    exercise([&](auto &character, auto tick) {
        lc1::CharacterIntent swing{};
        swing.swing_weapon = true;
        tick(0.2F, swing);
        character.take_damage(1);
        tick(0.5F, forward);
        check(character.timed_animation()->clip == CharacterAnimation::HitReact,
              "hit reaction interrupts slash and locks locomotion through the authored clip");
        character.take_damage(character.health().maximum());
        tick(3, forward);
        auto const death = *character.timed_animation();
        check(death.clip == CharacterAnimation::Death &&
                  death.seconds ==
                      (*character.animation_motion())[CharacterAnimation::Death].duration,
              "death keeps its last authored frame");
    });
    for (std::size_t index = 0; index < seen.size(); ++index)
        check(seen.test(index),
              std::format("never selected {}",
                          world.character(villager_id)
                              .model_config()
                              .animation_name(static_cast<CharacterAnimation>(index))));
}
} // namespace tests

int main(int argc, char **argv)
{
    if (argc == 3 && !std::string_view{argv[1]}.starts_with("--"))
        return tests::run_case("villager_activity",
                               [&] { tests::villager_activity(argv[1], argv[2]); });
    return tests::run(tests::cases, argc, argv);
}

namespace tests {
void caravan_robbery()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.players = {{1, 2}};
    data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    data.session.campaign = Campaign{};
    data.session.campaign->hour = 9;
    data.session.campaign->markets.push_back({100025, 0, 0, 0, 0});
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    gang.raid_zone = RaidZone{0, 32, 7};
    gang.members.clear();
    data.parties.push_back({.keyid = 4,
                            .faction = 3,
                            .leader = 100025,
                            .members = {100026, 100027, 100028},
                            .captives = {}});
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1) {
            c.x = 0;
            c.z = 33.2F;
            c.courage = 1;
            c.main_hand = 0;
            c.equipment.clear();
            c.patrol = true;
            c.journey =
                Journey{0,
                        0,
                        .5F,
                        {{0, 0, 33.2F, 30, false, 0, false}, {0, 0, 62, 1, false, 100025, true}}};
        }
        if (c.keyid == 100024) {
            c.x = 0;
            c.z = 32;
            c.body_yaw = 180;
            c.main_hand = 1001;
            c.combat_behavior = CombatBehavior::Aggressive;
        }
        if (c.keyid >= 100025)
            c.party = 4;
        if (c.keyid == 100026) {
            c.x = 10;
            c.z = 62;
        }
        if (c.keyid == 100027 || c.keyid == 100028) {
            c.x = 2;
            c.z = c.keyid == 100027 ? 41.F : 47.F;
            c.body_yaw = c.keyid == 100027 ? 0 : 180;
        }
        if (c.keyid == 100025)
            c.bag = {{1, 30}};
    }
    Save::write(slot.directory(), data);
    GameWorld w{Save{slot.directory()}, fixtures / "dialogs/bulletin.yaml", fixtures};
    auto &trader = w.character({1});
    for (int i = 0; i < 100 && !trader.hit_sequence(); ++i)
        w.update(.05F, {});
    check(trader.hit_sequence() && w.snapshot().session.southfield->robberies.value().empty(),
          "a raid hit without loot does not generate a robbery");
    check(trader.bag().add(game::moneta, 2), "fund the merchant");
    for (int i = 0; i < 150 && trader.bag().quantity_of(1); ++i)
        w.update(.05F, {});
    auto saved = w.snapshot();
    auto const &events = saved.session.southfield->robberies.value();
    check(events.size() == 1 && events.front().stolen == 2 && events.front().trader == 1 &&
              events.front().raider == 100024 && events.front().heard_by(1),
          "successive transfers in one raid make one report with the actual loss");
    auto const &report = events.front();
    check(report.heard_by(100027) && !report.heard_by(100028) && !report.heard_by(100026),
          "only the passerby facing the robbery sees it");
    auto arrive = [&](unsigned id, float x, float z) {
        auto &npc = *std::ranges::find(saved.characters, id, &SerializedCharacter::keyid);
        npc.x = x;
        npc.z = z;
    };
    auto talk = [&] {
        Save::write(slot.directory(), saved);
        w.load(Save{slot.directory()});
        w.update(0, {{PlayerId{1}, {.interact = true}}});
    };
    talk();
    auto read = [&] {
        auto state = capture_world(w);
        auto const &line = state.character({100026}).speech;
        check(line && !line->details.empty(), "innkeeper has a bulletin");
        return std::get<DialogBulletin>(line->details.front());
    };
    check(!read().incident && !read().grain, "the inn has no remote knowledge");
    w.set_local_hour(14);
    w.update(0, {});
    check(!read().incident, "elapsed time cannot deliver a report");
    arrive(100027, 11.5F, 62);
    auto &witness = *std::ranges::find(saved.characters, 100027U, &SerializedCharacter::keyid);
    auto health = witness.health_lost;
    witness.health_lost = witness.level.max_health();
    talk();
    check(!read().incident, "a dead witness cannot deliver a report");
    witness.health_lost = health;
    // The bystander brings the news to the merchant, who remains away from the inn.
    arrive(100027, 1, 62);
    talk();
    check(!read().incident, "the merchant learning the news does not inform the inn");
    auto relayed = w.snapshot();
    check(relayed.session.southfield->robberies.value().front().heard_by(100025),
          "the market heard the eyewitness");
    saved = std::move(relayed);
    arrive(100027, 11.5F, 62);
    talk();
    auto news = read();
    check(news.incident && news.incident->stolen == 2 && news.incident->source.value == 100027 &&
              news.grain == 0,
          "a returning passerby reports only what they learned, including the market quote");
    auto *d = w.dialogs().find(w.player(PlayerId{1}));
    check(d != nullptr, "the player is still talking to the innkeeper");
    w.update(.02F, {{PlayerId{1}, {.response_index = response_index(*d, "work")}}});
    auto jobs = read();
    check(jobs.incident && jobs.incident->raider.value == 100024 && jobs.incident->bounty &&
              jobs.delivery_fee,
          "jobs identify the robber and the grain shortage");
    check(w.character({100025}).bag().add(game::grain, 1), "restock the market");
    w.set_local_hour(10);
    w.update(0, {});
    check(read().delivery_fee, "the inn has not heard about the restock yet");
    saved = w.snapshot();
    arrive(100027, 1, 62);
    talk();
    saved = w.snapshot();
    arrive(100027, 11.5F, 62);
    talk();
    check(read().grain == 1, "a second visit brings the new quote");
    auto const expiry = saved.session.southfield->robberies.value().front().arrival + 24;
    w.set_local_hour(expiry - .01);
    w.update(0, {});
    check(read().incident.has_value(), "a lead lasts a full day after it reaches the inn");
    w.set_local_hour(expiry);
    w.update(0, {});
    check(!read().incident, "an expired lead no longer offers work");
}

void robbery_reward()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    data.session.southfield->robberies.value().push_back({2, 100024, 3, 0, 63, 7, 8});
    data.session.southfield->robberies.value().front().accounts.value().push_back({100026, 2, 1});
    auto &gang = *std::ranges::find(data.parties, 3U, &SerializedParty::keyid);
    gang.faction = 2;
    gang.raid_zone = RaidZone{0, 63, 4};
    for (auto &c : data.characters) {
        c.companion_order = CompanionOrder::None;
        if (c.keyid == 1)
            c.main_hand = 1001;
        if (c.keyid == 100024) {
            c.x = 0;
            c.z = 63;
            c.health_lost = c.level.max_health() - 1;
            c.main_hand = 0;
            c.equipment.clear();
        }
        if (c.keyid == 100026)
            c.bag = {{1, 20}};
    }
    Save::write(slot.directory(), data);
    GameWorld w{Save{slot.directory()}, fixtures / "dialogs/bulletin.yaml", fixtures};
    update_world(w, 0, {.player_intent = {.swing_weapon = true}});
    w.update(.3F, {});
    auto saved = w.snapshot();
    check(saved.session.southfield->robberies.value().front().victor == 1,
          "defeat credits the party");
    Save::write(slot.directory(), saved);
    w.load(Save{slot.directory(), std::vector<SerializedPlayer>{}});
    w.set_local_hour(saved.session.southfield->robberies.value().front().arrival + 24);
    w.update(0, {});
    saved = w.snapshot();
    check(std::ranges::any_of(saved.session.southfield->robberies.value(),
                              [](auto const &r) { return r.payable(1, 100026); }),
          "the party keeps its earned bounty while disconnected past the notice deadline");
    saved.session.players = {{1, 1}};
    auto &actor = *std::ranges::find(saved.characters, 1U, &SerializedCharacter::keyid);
    actor.x = 40;
    actor.z = 66;
    actor.body_yaw = 0;
    for (int i = 0; i < 2; ++i) {
        Save::write(slot.directory(), saved);
        w.load(Save{slot.directory()});
        w.update(0, {{PlayerId{1}, {.interact = true}}});
        for (auto id : {"work", "claim"}) {
            auto *d = w.dialogs().find(w.player(PlayerId{1}));
            check(d != nullptr, "speak to the host after returning");
            w.update(.02F, {{PlayerId{1}, {.response_index = response_index(*d, id)}}});
        }
        saved = w.snapshot();
        check(w.player(PlayerId{1}).bag().quantity_of(1) == Robbery::bounty &&
                  w.character({100026}).bag().quantity_of(1) == 20 - Robbery::bounty,
              "the host pays the party exactly once across reloads");
    }
}

void robbery_legacy()
{
    using namespace lc1;
    TestSaveSlot slot;
    std::ofstream{slot.directory() / "session.yaml"} << R"(players: []
example: 0
southfield:
  merchant: 100025
  host: 100026
  traveller: 100027
  farmer: 100028
  hour: 32
  guest: 0
  checkout: 0
  robberies:
    - {trader: 2, raider: 100024, gang: 3, x: 0, z: 63, hour: 7, arrival: 8, stolen: 1, victor: 1, paid: false, accounts: [{person: 100026, source: 2, stolen: 1, resolved: false}]}
    - {trader: 2, raider: 100025, gang: 3, x: 0, z: 64, hour: 7, arrival: 8, stolen: 1, victor: 1, paid: false, npc_victory: true, accounts: [{person: 100026, source: 2, stolen: 1, resolved: false}]}
)";
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    world.update(0, {});
    auto const saved = world.snapshot();
    auto const &jobs = saved.session.southfield->robberies.value();
    check(jobs.size() == 1 && jobs.front().raider == 100024 && jobs.front().payable(1, 100026),
          "legacy unpaid rewards survive while known NPC victories expire");
}

void southfield_services()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    constexpr PlayerId player{1};
    data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    auto place = [&](unsigned id, float x, float z) -> SerializedCharacter & {
        auto &c = *std::ranges::find(data.characters, id, &SerializedCharacter::keyid);
        c.x = x;
        c.y = 0;
        c.z = z;
        c.bag = {{moneta.keyid, 10}};
        return c;
    };
    place(1, 16, 124).base_walk_speed = 1.6F;
    place(100025, 16, 121.4F).bag.push_back({grain.keyid, 1});
    place(100026, 29.5F, 147.6F);
    place(100027, 33.9F, 144);
    place(100028, 19, 122).bag.push_back({grain.keyid, 2});
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, fixtures / "dialogs/southfield.yaml", fixtures};
    auto step = [&](int choice = -1) {
        world.update(1.F / 60, {{player, {.response_index = choice}}});
    };
    auto quantity = [&](unsigned id, ResourceDefinition const &item) {
        return world.character({id}).bag().quantity_of(item.keyid);
    };
    auto order = [&](unsigned vendor, std::string_view id) {
        auto &customer = world.player(player);
        if (!world.dialogs().find(customer))
            world.update(0, {{player, {.interact = true}}});
        auto const *dialog = world.dialogs().find(customer);
        check(dialog && dialog->target()->id().value == vendor, "customer addresses the vendor");
        step(response_index(*dialog, id));
    };
    step(0);
    check(quantity(1, grain) == 0, "standing by a stall does not authorize a purchase");
    order(100025, "BuyGrain");
    check(quantity(1, grain) == 1 && quantity(1, moneta) == 7 && quantity(100025, moneta) == 13 &&
              quantity(100025, grain) == 0,
          "market purchase transfers the last sack and payment");
    order(100025, "BuyGrain");
    check(quantity(1, moneta) == 7, "an empty stall cannot charge again");
    world.set_local_hour(12);
    step();
    check(quantity(100026, meal) == 0, "the kitchen cannot cook grain already sold to the player");
    order(100025, "SellGrain");
    check(quantity(1, grain) == 0 && quantity(100025, grain) == 1 && quantity(1, moneta) == 9,
          "the vendor buys back grain from the player");

    order(100025, "timber");
    check(world.player(player).bag().add(wood, 1), "prepare timber");
    order(100025, "SellWood");
    check(quantity(1, wood) == 0 && quantity(100025, wood) == 1 && quantity(1, moneta) == 10,
          "the merchant pays for delivered timber");
    order(100025, "BuyWood");
    check(quantity(1, wood) == 1 && quantity(100025, wood) == 0 && quantity(1, moneta) == 9,
          "the merchant resells the delivered bundle");
    world.set_local_hour(18);
    order(100025, "SellWood");
    check(quantity(1, wood) == 1 && quantity(1, moneta) == 9, "closing time stops an open trade");

    place(1, 29.5F, 145.5F).body_yaw = 180;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    world.set_local_hour(12);
    step();
    check(quantity(100026, meal) == 2 && quantity(100025, grain) == 0 &&
              quantity(100026, moneta) == 7,
          "noon procurement buys one sack and prepares two meals");
    order(100026, "TreatTraveller");
    check(quantity(1, moneta) == 7 && quantity(100026, meal) == 1 &&
              quantity(100027, moneta) == 10 && quantity(1, meal) == 0,
          "a round comes from the kitchen at the customer's expense");
    world.load(Save{slot.directory()});
    world.set_local_hour(12);
    step();
    order(100026, "BuyMeal");
    check(quantity(1, meal) == 1 && quantity(100026, meal) == 1,
          "tavern sells the actual prepared stock");
    world.set_local_hour(18);
    order(100026, "RentBed");
    check(world.snapshot().session.southfield->guest == 100027 && quantity(1, moneta) == 7 &&
              quantity(100026, meal) == 0,
          "traveller buys dinner and holds the only bed before the player can pay");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    order(100026, "RentBed");
    check(world.local_hour() == 18 && quantity(1, moneta) == 7 && quantity(100027, moneta) == 5 &&
              capture_world(world).players.at(player).service->occupied,
          "reload keeps the guest without double charging");
    world.set_local_hour(32);
    order(100026, "RentBed");
    check(world.snapshot().session.southfield->guest == 1 && quantity(1, moneta) == 5 &&
              quantity(100025, grain) == 1 && quantity(100028, grain) == 1,
          "checkout and delivery at opening allow a new reservation");

    world.update(0, {{player, {.interact = true}}});
    auto &actor = world.player(player);
    auto walk = [&](glm::vec3 direction, int frames) {
        for (int i = 0; i < frames; ++i)
            actor.walk(.0625F, world.continent(), direction, false, true);
    };
    walk({-1, 0, 0}, 25);
    walk({0, 0, -1}, 20);
    walk({-1, 0, 0}, 20);
    check(actor.position().x < 25.2F, "the tavern door opens onto the street");
    walk({1, 0, 0}, 20);
    walk({0, 0, -1}, 60);
    walk({1, 0, 0}, 65);
    check(std::abs(actor.position().y - 3) < .01F, "stairs reach the loft landing");
    walk({0, 0, 1}, 22);
    walk({-1, 0, 0}, 33);
    step();
    step(0);
    auto view = capture_world(world).players.at(player).service;
    check(view && view->sleeping, "a paying guest can rest beside the bed");
    actor.take_damage(1);
    step();
    check(world.local_hour() == 32, "damage interrupts rest without accelerating time");
    for (int i = 0; i < 60; ++i)
        step();
    step(0);
    for (int i = 0; i < 25; ++i)
        world.update(1.F, {});
    auto rested = world.snapshot().session.southfield;
    check(rested && rested->hour == 56 && !rested->guest && quantity(100028, grain) == 0 &&
              quantity(100025, grain) == 1 && quantity(100026, meal) == 1,
          "rest advances through lunch, supper and the following morning exactly once");
}
} // namespace tests
