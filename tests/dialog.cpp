#include "lc1/game/dialog/dialog.hpp"
#include "cases.hpp"
#include "character-lookup.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/ui/dialog-presentation.hpp"
#include "lc1/game/ui/translations.hpp"
#include "lc1/game/world/interactable.hpp"
#include "lc1/game/world/southfield.hpp"
#include "support/check.hpp"
#include "support/fixtures.hpp"

#include <algorithm>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace tests {

template <typename Function> void rejects(Function function, std::string_view message)
{
    try {
        function();
    }
    catch (lc1::Error const &) {
        return;
    }
    throw std::runtime_error(std::string{message});
}

lc1::Continent make_world()
{
    return lc1::Continent{{
        .origin = {-16.0F, -16.0F},
        .tile_size = 16.0F,
        .tiles = std::vector(2, std::vector<lc1::TileData>(2)),
        .spawn = {0.0F, 0.0F, 0.0F},
        .patches = {},
        .blocks = {},
        .regions = {{lc1::RegionId{1}, "Plain", lc1::RegionType::Plain}},
        .locations = {},
        .roads = {},
    }};
}

lc1::CharacterInit config(std::uint32_t id, std::string name, lc1::Party &party,
                          lc1::Recruitment terms = {})
{
    return {.keyid = id,
            .name = std::move(name),
            .gender = lc1::Gender::Male,
            .age = 18,
            .party = &party,
            .level = 1,
            .recruitment = terms,
            .equipment = {},
            .main_hand = nullptr};
}

struct World {
    lc1::Continent continent = make_world();
    lc1::Faction faction{1, "Faction"};
    lc1::Party party;
    lc1::Party other;
    lc1::Character player{continent, {.position = continent.spawn()}, config(1, "Player", party)};
    lc1::Character captive{continent, {.position = continent.spawn()}, config(2, "Captive", party)};
    lc1::Character leader{continent, {.position = continent.spawn()}, config(3, "Leader", other)};
    lc1::Character worker{continent,
                          {.position = continent.spawn()},
                          config(4, "Worker", other, {.type = lc1::ServiceType::Volunteer})};
    lc1::Character passerby{
        continent, {.position = continent.spawn()}, config(5, "Passerby", other)};

    lc1::AiContext bindings;
    std::vector<std::unique_ptr<lc1::CharacterController>> controllers;

    explicit World(lc1::DialogSystem const &dialogs)
        : party(1, faction.keyid()), other(2, faction.keyid()),
          bindings(dialogs, character_lookup({&player, &captive, &leader, &worker, &passerby}))
    {
        for (auto *character : {&captive, &leader, &worker, &passerby}) {
            auto &controller = controllers.emplace_back(
                std::make_unique<lc1::IdleAiCharacterController>(bindings));
            character->set_controller(controller.get());
        }
        party.restore_roster(&player, {}, {&captive});
        other.restore_roster(&leader, {&worker, &passerby}, {});
    }

    auto participants()
    {
        // Deliberately unordered: the scheduler must make stable decisions.
        return std::array{&worker, &player, &passerby, &leader, &captive};
    }
};

void tick(lc1::DialogSystem &system, World const &world, float seconds = 1.5F)
{
    // Empty scheduling roster advances existing sessions without initiating new ones.
    system.update(seconds, {}, std::array{lc1::DialogPlayer{&world.player, false}});
}

void rules_and_lifecycle(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    lc1::DialogCatalog catalog{path};
    check(catalog.select(world.player, world.captive, lc1::DialogTrigger::Interaction) == "recruit",
          "recruitment takes precedence over same-party dialogue");
    check(catalog.select(world.player, world.leader, lc1::DialogTrigger::Interaction) == "greeting",
          "an unrelated leader uses the fallback");
    check(catalog.select(world.player, world.passerby, lc1::DialogTrigger::Interaction) ==
                  "greeting" &&
              catalog.select(world.passerby, world.player, lc1::DialogTrigger::Nearby) !=
                  "request_recruitment",
          "a passerby without an offer cannot be invited or volunteer");
    rejects([&] { world.party.recruit(world.player, world.passerby); },
            "direct recruitment cannot bypass the resident's eligibility");
    check(world.passerby.party() == &world.other && world.other.has_member(world.passerby.id()),
          "a refused recruitment leaves the original roster intact");
    rejects([&] { catalog.script("missing"); }, "unknown script ids fail");

    auto const &greeting = catalog.script("greeting");
    lc1::Dialog first{greeting};
    lc1::Dialog second{greeting};
    check(first.start(world.player, world.leader) && second.start(world.worker, world.passerby),
          "two conversations can use the same greeting");
    first.clear();
    check(first.current_node_id().empty() && first.line("greeting").node_id.empty() &&
              first.response_count() == 0 && second.current_node_id() == greeting.entry &&
              second.talker() == &world.worker && second.target() == &world.passerby,
          "clearing one conversation preserves the other's participants and progress");
    second.clear();

    lc1::InteractableCharacter interaction{&world.captive, &system};
    check(interaction.can_interact(world.player),
          "interactive characters query shared availability");
    interaction.interact(world.player);
    auto *dialog = system.find(world.player);
    check(dialog && dialog == system.find(world.captive) &&
              system.dialog_id(world.player) == "recruit",
          "both participants share the selected session");
    check(!system.start(world.player, world.leader) && !system.start(world.worker, world.captive) &&
              !system.start(world.captive, world.player) &&
              !system.start(world.worker, world.worker),
          "busy talkers, busy targets and self conversations are rejected");
    check(system.start(world.leader, world.worker), "disjoint pairs can talk concurrently");
    world.party.recruit(world.player, world.captive);
    check(catalog.select(world.player, world.captive, lc1::DialogTrigger::Interaction) ==
                  "companion" &&
              system.dialog_id(world.player) == "recruit",
          "state changes affect the next entry without replacing an active conversation");
    dialog->respond(world.player, 0);
    check(!dialog->displaying_response() && dialog->response_id(0) == "goodbye" &&
              dialog->current_node_id() == "greeting",
          "a stale invitation refreshes without shifting the selection to goodbye");
    check(system.interrupt(world.captive) && !system.find(world.player) &&
              system.find(world.worker),
          "either participant can interrupt without affecting a different pair");
    check(system.start(world.player, world.captive) &&
              system.dialog_id(world.player) == "companion",
          "manual retries ignore ambient cooldown and reselect from current state");
    check(system.interrupt(world.player) && !system.interrupt(world.player),
          "interruption is safe to repeat");
    world.leader.move(world.continent, {6.0F, 0.0F, 0.0F});
    tick(system, world, 0.0F);
    check(!system.find(world.worker), "separation ends NPC conversations too");
    check(!system.can_start(world.player, world.leader), "starting range is enforced");
}

void opening_selection(std::filesystem::path const &path)
{
    using namespace lc1;
    DialogSystem system{path.parent_path() / "openings.yaml"};
    World world{system};
    auto visit = [&](Character &resident) {
        check(system.start(world.player, resident), "open a conversation");
        auto const *dialog = system.find(world.player);
        auto line = dialog->line(system.dialog_id(world.player));
        check(dialog->speaker() == &resident && dialog->respondent() == &world.player &&
                  dialog->response_count() > 0 && dialog->current_node_id() == line.node_id,
              "the selected opening owns the published line and replies");
        system.interrupt(world.player);
        return line;
    };
    auto const first = visit(world.worker);
    check(first.node_id != visit(world.passerby).node_id,
          "consecutive residents have different initial topics");
    check(system.can_start(world.player, world.worker), "a preview is eligible");
    check(visit(world.worker).node_id != first.node_id &&
              visit(world.worker).node_id == first.node_id,
          "only actual starts with this resident advance the two topics");
    system.reset();
    check(visit(world.worker).node_id == first.node_id, "reloading clears the rotation");

    auto const chat = [&](Character &listener) {
        tick(system, world, system.catalog().settings().cooldown_seconds);
        check(system.start(world.worker, listener, DialogTrigger::Nearby), "start idle chat");
        auto const opening = system.find(listener)->line(system.dialog_id(listener));
        system.interrupt(listener);
        return opening.node_id;
    };
    auto const topic = chat(world.player);
    check(topic != chat(world.leader), "idle topics follow the initiator across listeners");

    world.worker.ai_controller()->set_order(CompanionOrder::Wait);
    auto const waiting = visit(world.worker);
    check(waiting.dialog_id == "orders" && waiting.node_id == "greeting",
          "a rule without overrides uses the original script entry");
    world.worker.take_damage(1, false);
    check(visit(world.worker).node_id == "reply",
          "the first matching state overrides a lower priority opening on the next visit");
}

void bounty_opening(std::filesystem::path const &path)
{
    using namespace lc1;
    DialogSystem system{path.parent_path() / "openings.yaml"};
    World world{system};
    for (auto const opening : {"greeting", "news"}) {
        check(system.start(world.player, world.worker), "start a merchant conversation");
        auto *dialog = system.find(world.player);
        check(dialog->current_node_id() == opening, "rotate the merchant's greeting");
        auto const count = dialog->response_count();
        dialog->offer_bounties({{1, 2, 10, 0, 0}});
        check(dialog->response_id(count) == "bounty_ask",
              "each opening appends the bounty after the merchant's own replies");
        if (dialog->current_node_id() == "greeting") {
            check(dialog->response_id(0) == "chat", "the original reply stays first");
            dialog->respond(world.player, 0);
            tick(system, world);
            check(dialog->current_node_id() == "news" && dialog->response_count() == 1 &&
                      dialog->response_id(0) == "goodbye",
                  "the same node reached as a follow-up does not offer bounties");
        }
        system.interrupt(world.player);
    }
}

void archer_opening(std::filesystem::path const &path)
{
    using namespace lc1;
    RangedWeapon bow{game::bow.keyid, {.attack = 10, .range = 20}};
    MeleeWeapon sword{game::sword.keyid, {.attack = 5, .range = 1}};
    DialogSystem system{path.parent_path() / "openings.yaml"};
    World world{system};
    auto &archer = world.worker;
    auto const visit = [&] {
        check(system.start(world.leader, archer), "start an equipment conversation");
        auto line = system.find(archer)->line(system.dialog_id(archer));
        system.interrupt(archer);
        return line;
    };
    check(archer.bag().add(game::bow, 1) && archer.equip(game::bow, bow) &&
              archer.bag().add(game::bodkin, 1),
          "equip a bow with one non-default arrow");
    check(visit().node_id == "greeting", "usable special arrows count as ammunition");
    check(archer.bag().remove(game::bodkin, 1) && visit().node_id == "reply",
          "the last arrow changes the opening");
    check(archer.bag().add(game::sword, 1) &&
              archer.equip(game::sword, sword, WeaponChange::Combat) && visit().node_id == "reply",
          "switching to a sidearm in combat preserves the shortage");
    check(archer.bag().add(game::arrow, 1) && visit().dialog_id == "visitor",
          "a resupplied swordsman no longer asks for arrows");
}

void npc_initiates_and_player_decides(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    check(!system.start(world.captive, world.player, lc1::DialogTrigger::Nearby),
          "ambient conversations observe the initial quiet period");
    tick(system, world, 8.0F);
    check(system.start(world.captive, world.player, lc1::DialogTrigger::Nearby),
          "NPCs can initiate a recruitment request to the player");
    auto *dialog = system.find(world.player);
    check(system.dialog_id(world.player) == "request_recruitment" &&
              dialog->speaker() == &world.captive && dialog->respondent() == &world.player &&
              dialog->line("request_recruitment").target_name == "Player",
          "roles describe actual speakers and decision makers, not who initiated");
    tick(system, world, 10.0F);
    check(!dialog->displaying_response() && world.party.members().empty(),
          "NPC automation never answers on behalf of the player");
    dialog->respond(world.captive, 0);
    dialog->respond(world.leader, 0);
    check(world.party.members().empty(), "other participants cannot submit the player's response");
    dialog->respond(world.player, 1);
    check(dialog->speaker() == &world.player && !dialog->respondent() &&
              dialog->line("request_recruitment").choice_id == "decline" &&
              dialog->response_count() == 0,
          "a refusal is displayed as the player's speech before closing");
    tick(system, world);
    check(!system.find(world.player) && world.party.captives().size() == 1 &&
              !system.can_start(world.captive, world.player, lc1::DialogTrigger::Nearby),
          "refusal preserves membership and imposes an ambient cooldown");
    tick(system, world, 29.0F);
    check(!system.can_start(world.captive, world.player, lc1::DialogTrigger::Nearby),
          "ambient cooldown lasts its configured duration");
    tick(system, world, 1.0F);
    check(system.start(world.captive, world.player, lc1::DialogTrigger::Nearby),
          "ambient requests become eligible after the cooldown");
    dialog = system.find(world.player);
    auto *const original_controller = world.captive.controller();
    dialog->respond(world.player, 0);
    check(world.party.members().size() == 1 && world.party.captives().empty() &&
              world.captive.party() == &world.party &&
              world.captive.controller() == original_controller && dialog->displaying_response(),
          "explicit Target recruiter roles let the player recruit an initiating NPC");
    auto request = world.captive.controller()->decide(0.1F);
    check(request.move == glm::vec2{} && !request.swing_weapon && request.body_direction &&
              world.captive.companion_order() == lc1::CompanionOrder::Follow,
          "recruitment keeps the existing AI and pauses following during the active dialog");
    world.party.command(world.player, world.captive, lc1::CompanionOrder::Wait);
    request = world.captive.controller()->decide(0.1F);
    check(world.captive.controller() == original_controller && request.move == glm::vec2{} &&
              !request.swing_weapon && request.body_direction &&
              world.captive.companion_order() == lc1::CompanionOrder::Wait,
          "the same AI accepts a wait order during the active dialog");
    world.party.command(world.player, world.captive, lc1::CompanionOrder::Follow);
    dialog->respond(world.player, 0);
    check(world.party.members().size() == 1,
          "repeated input cannot repeat an action during a reply");
    tick(system, world);
    check(dialog->current_node_id() == "joined" && dialog->speaker() == &world.captive,
          "the initiating NPC speaks the acknowledgement");
    dialog->respond(world.player, 0);
    tick(system, world);
    check(!system.find(world.player), "the final response releases both participants");
    world.player.move(world.continent, {4, 0, 0});
    world.captive.update(0.1F, world.continent);
    check(world.captive.position().x > 0 &&
              world.captive.companion_order() == lc1::CompanionOrder::Follow,
          "the existing controller resumes following when its bound dialog ends");
}

void two_human_participants(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    std::array const players{lc1::DialogPlayer{&world.player, true},
                             lc1::DialogPlayer{&world.leader, false}};
    check(system.start(world.leader, world.player),
          "a human-controlled character can initiate dialogue with another");
    auto const before = system.find(world.leader)->current_node_id();
    system.update(3, {}, players);
    check(system.find(world.leader)->current_node_id() == before &&
              !system.find(world.leader)->displaying_response(),
          "the second human waits for manual input in a player-to-player conversation");
    system.find(world.leader)->respond(world.player, 0);
    check(!system.find(world.leader)->displaying_response(),
          "the other player cannot answer for the respondent");
    system.find(world.leader)->respond(world.leader, 1);
    check(system.find(world.leader)->displaying_response(),
          "the bound respondent can choose manually");
    system.clear();
    auto roster = world.participants();
    system.update(8, roster, players);
    check(!system.find(world.leader),
          "ambient request gating applies independently to the second player");
}

void npc_policy_and_limits(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    check(system.start(world.leader, world.worker),
          "NPC-only conversations can use interaction rules");
    auto *dialog = system.find(world.leader);
    check(dialog->speaker() == &world.worker && dialog->respondent() == &world.leader,
          "node speaker and respondent are independent");
    tick(system, world, 0.0F);
    check(!dialog->displaying_response(),
          "NPC replies wait instead of skipping the displayed line");
    tick(system, world);
    check(dialog->displaying_response() && dialog->speaker() == &world.leader &&
              dialog->line("companion").choice_id == "chat",
          "NPCs choose the highest-priority available response");
    tick(system, world);
    check(dialog->current_node_id() == "reply" && dialog->speaker() == &world.worker,
          "NPC answers advance to the next authored turn");
    tick(system, world);
    tick(system, world);
    check(!system.find(world.leader) && !system.find(world.worker),
          "NPC-only dialogue completes without player input");

    check(system.start(world.player, world.captive),
          "the player can start while other NPCs cool down");
    tick(system, world, 90.0F);
    check(!system.find(world.player), "unanswered or looping sessions have a bounded lifetime");
    rejects([&] { tick(system, world, -1.0F); }, "negative time is rejected");
    rejects([&] { tick(system, world, std::numeric_limits<float>::quiet_NaN()); },
            "non-finite time is rejected");
}

void ambient_scheduling_and_patrol(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    auto const participants = world.participants();
    system.update(7.0F, participants, std::array{lc1::DialogPlayer{&world.player, false}});
    check(!system.find(world.captive), "NPCs do not initiate immediately on load");
    system.update(1.0F, participants, std::array{lc1::DialogPlayer{&world.player, false}});
    check(!system.find(world.player) && system.find(world.captive) == system.find(world.leader) &&
              system.find(world.worker) == system.find(world.passerby) &&
              system.find(world.worker) != system.find(world.captive),
          "deferred player requests allow stable disjoint NPC pairs in an unordered roster");
    auto const *first = system.find(world.captive);
    check(first->talker() == &world.captive && first->target() == &world.leader,
          "equal-distance scheduling uses character ids as a stable tie break");

    lc1::DemoAiCharacterController patrol_controller{
        world.bindings, std::array{&world.player},
        std::vector<lc1::Waypoint>{{.position = world.continent.spawn()},
                                   {.position = {4.0F, 0.0F, 0.0F}}},
        0.5F};
    world.captive.set_controller(&patrol_controller);
    auto const original = world.captive.position();
    auto const talking = world.captive.controller()->decide(0.1F);
    check(talking.body_direction && talking.move == glm::vec2{} && !talking.swing_weapon,
          "bound dialog lookup overrides patrol movement and attacks");
    world.captive.update(0.1F, world.continent);
    check(world.captive.position() == original && world.captive.controller(),
          "conversation pauses patrol without deleting its controller");
    system.interrupt(world.captive);
    world.captive.update(0.1F, world.continent);
    check(world.captive.melee().sequence() == 1 && world.captive.position() == original,
          "the resumed unarmed NPC attacks its nearby target before moving");
    patrol_controller.forget_action_target(world.player);
    world.captive.update(lc1::combat::swing_duration, world.continent);
    world.captive.update(0.1F, world.continent);
    check(world.captive.position().x > original.x && world.captive.controller(),
          "interruption resumes the same patrol controller");
    world.captive.request_jump();
    check(system.start(world.captive, world.leader), "a new dialog pauses patrol again");
    world.captive.update(0.1F, world.continent);
    check(!world.captive.on_ground(), "paused controllers do not pause physical simulation");

    lc1::DialogSystem requests{path};
    World another{requests};
    auto const roster = another.participants();
    requests.update(8.0F, roster, std::array{lc1::DialogPlayer{&another.player, true}});
    auto const *request = requests.find(another.player);
    check(request && request->talker() == &another.captive &&
              request->respondent() == &another.player,
          "idle players can receive a nearby NPC's request");
    check(requests.find(another.worker) && requests.find(another.leader),
          "NPC dialogue continues alongside the player's conversation");
}

void nearby_search_boundaries(std::filesystem::path const &path)
{
    lc1::DialogSystem system{path};
    World world{system};
    // Lower id wins an equal-distance tie even when X sorting visits it last.
    world.captive.move(world.continent, {1, 0, 0});
    world.leader.move(world.continent, {-1, 0, 0});
    world.worker.move(world.continent, {0, 0, 8});
    world.passerby.move(world.continent, {0, 0, -8});
    auto const roster = world.participants();
    system.update(8.0F, roster, {});
    auto const *dialog = system.find(world.player);
    check(dialog && dialog->target() == &world.captive,
          "equal-distance targets use keyid rather than X traversal order");
    system.clear();
    check(!system.find(world.player) && system.dialog_id(world.captive).empty(),
          "clear removes participant indices");
    world.captive.move(world.continent, {3, 0, 0});
    world.leader.move(world.continent, {-7, 0, 0});
    system.update(0.0F, roster, {});
    check(system.find(world.player) && system.find(world.player)->target() == &world.captive,
          "targets exactly on the positive X radius boundary are included");
    system.interrupt(world.player);
    check(!system.find(world.player) && !system.find(world.captive),
          "interrupt removes both participant indices");
    check(system.start(world.player, world.captive),
          "manual interaction remains immediate after interruption");
    system.find(world.player)->clear();
    check(!system.find(world.captive) && system.dialog_id(world.player).empty(),
          "directly cleared borrowed conversations are no longer visible");
    check(system.start(world.player, world.captive),
          "a directly cleared conversation can be replaced before the next update");
    tick(system, world, 90.0F);
    check(!system.find(world.player) && system.dialog_id(world.captive).empty(),
          "timeout removes participant indices");
    system.clear();
    world.captive.move(world.continent, {-8, 0, 0});
    system.update(0.0F, roster, {});
    check(system.find(world.player) && system.find(world.player)->target() == &world.captive,
          "targets exactly on the negative X radius boundary are included");
}

void invalid_catalogs(std::filesystem::path const &path)
{
    struct TemporaryDirectory {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("lc1-dialog-catalog-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        TemporaryDirectory() { std::filesystem::create_directories(path); }

        ~TemporaryDirectory()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } directory;

    std::filesystem::copy(path.parent_path(), directory.path,
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing);
    auto input = std::ifstream{path};
    std::string const original{std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{}};
    auto replaced = [&](std::string_view from, std::string_view to) {
        auto text = original;
        auto const pos = text.find(from);
        check(pos != std::string::npos, "catalog test replacement exists");
        text.replace(pos, from.size(), to);
        return text;
    };
    auto malformed = [&](std::string const &text, std::string_view message) {
        {
            auto output = std::ofstream{directory.path / "catalog.yaml"};
            output << text;
        }
        rejects([&] { lc1::DialogCatalog catalog{directory.path / "catalog.yaml"}; }, message);
    };
    malformed(replaced("version: 1", "version: 2"), "unsupported catalog versions fail");
    malformed(replaced("file: recruit.yaml", "file: ../recruit.yaml"), "lexical file escapes fail");
    malformed(replaced("file: recruit.yaml", "file: /tmp/recruit.yaml"),
              "absolute script paths fail");
    malformed(replaced("id: greeting", "id: recruit"), "duplicate script ids fail");
    malformed(replaced("dialog: recruit", "dialog: missing"), "dangling rule references fail");
    malformed(replaced("dialog: recruit", "dialog: recruit, openings: [greeting, missing]"),
              "all openings must belong to the selected script");
    malformed(replaced("conditions: [CanRecruit]", "conditions: []"), "empty rule conditions fail");
    malformed(replaced("trigger: Interaction", "trigger: Unknown"), "unknown triggers fail");
    malformed(replaced("line_seconds: 1.5", "line_seconds: 0"), "zero line duration fails");
    malformed(replaced("cooldown_seconds: 30.0", "cooldown_seconds: -1"),
              "negative cooldown fails");
    malformed(replaced("end_distance: 5.0", "end_distance: 1.0"), "inverted distance limits fail");
    malformed(replaced("dialog: small_talk", "dialog: small_talk, idle_chat_interval: -1"),
              "negative idle chat intervals fail");
    malformed(original + "typo: true\n", "unknown catalog fields fail");

    {
        auto text = replaced("dialog: small_talk", "dialog: small_talk, idle_chat_interval: 60");
        auto const recruitment = text.find("conditions: [CanBeRecruited]");
        text.insert(recruitment, "minimum_target_renown: 100, ");
        std::ofstream{directory.path / "catalog.yaml"} << text;
        lc1::DialogSystem chats{directory.path / "catalog.yaml"};
        World crowd{chats};
        auto roster = crowd.participants();
        auto participants = [&] {
            return std::ranges::count_if(roster, [&](auto *actor) { return chats.find(*actor); });
        };
        chats.update(8, roster, {});
        check(participants() == 0, "the initial delay does not trigger a wave of idle chat");
        chats.update(60, roster, {});
        check(participants() == 2, "a crowd starts only one local conversation");
        chats.reset();
        crowd.worker.move(crowd.continent, {12, 0, 0});
        crowd.passerby.move(crowd.continent, {12, 0, 0});
        chats.update(68, roster, {});
        check(participants() == 4, "distant groups can chat independently");
        chats.reset();
        crowd.worker.ai_controller()->set_order(lc1::CompanionOrder::Follow);
        std::array pair{&crowd.worker, &crowd.passerby};
        chats.update(68, pair, {});
        check(participants() == 0, "neither side interrupts a follow order with idle chat");
        lc1::PatrolAiCharacterController patrol{
            crowd.bindings,
            {{.position = crowd.worker.position()},
             {.position = crowd.worker.position() + glm::vec3{0, 0, 3}}},
            0.1F};
        crowd.worker.set_controller(&patrol);
        crowd.worker.update(0.1F, crowd.continent);
        chats.update(60, pair, {});
        check(crowd.worker.moving() && participants() == 0,
              "a passing patrol neither starts nor receives idle chat");
        check(chats.start(crowd.worker, crowd.passerby), "manual interaction remains available");
    }

    {
        std::ofstream{directory.path / "catalog.yaml"}
            << replaced("conditions: [CanBeRecruited]",
                        "minimum_target_renown: 7, conditions: [CanBeRecruited]");
        lc1::DialogCatalog offers{directory.path / "catalog.yaml"};
        lc1::DialogSystem dialogs{path};
        World roster{dialogs};
        for (auto renown : {6U, 7U}) {
            lc1::Party group{9, 1};
            auto init = config(10, "Captain", group);
            init.renown = renown;
            lc1::Character captain{roster.continent, {}, init};
            group.restore_roster(&captain, {}, {});
            check((offers.select(roster.worker, captain, lc1::DialogTrigger::Nearby) ==
                   "request_recruitment") == (renown >= 7),
                  "an unsolicited offer requires the target leader's configured renown");
            check(offers.select(captain, roster.worker, lc1::DialogTrigger::Interaction) ==
                      "recruit",
                  "approach threshold does not gate manual invitations");
        }
    }

    // Participant filters and AND conditions use the same resolver as default content.
    auto custom = replaced("talker: 0, target: 0, conditions: [CanRecruit]",
                           "talker: 1, target: 2, conditions: [SameParty, CanRecruit]");
    {
        auto output = std::ofstream{directory.path / "catalog.yaml"};
        output << custom;
    }
    lc1::DialogCatalog catalog{directory.path / "catalog.yaml"};
    lc1::DialogSystem system{path};
    World world{system};
    check(catalog.select(world.player, world.captive, lc1::DialogTrigger::Interaction) == "recruit",
          "character filters can specialize a rule");
    check(catalog.select(world.leader, world.worker, lc1::DialogTrigger::Interaction) ==
              "companion",
          "nonmatching character filters fall through to later rules");
    check(catalog.select(world.player, world.worker, lc1::DialogTrigger::Interaction) == "greeting",
          "a true recruit condition alone cannot override mismatching participant filters");
    world.party.recruit(world.player, world.captive);
    check(catalog.select(world.player, world.captive, lc1::DialogTrigger::Interaction) ==
              "companion",
          "all conditions must still hold after a state change");
}

void unicode_catalog(std::filesystem::path const &)
{
    // A later branch and its answer must be drawable before any conversation starts.
    lc1::DialogCatalog const catalog{fixtures / "dialogs/unicode/catalog.yaml"};
    auto const base = std::filesystem::temp_directory_path() /
                      std::format("lc1-translation-{}",
                                  std::chrono::steady_clock::now().time_since_epoch().count());
    auto const root = base / "locale";
    std::filesystem::create_directories(root / "dialogs");
    std::ofstream{base / "residents.yaml"} << R"(residents:
  - {id: 41, original: Smith, role: smith}
  - {id: 42, original: Porter Ron, role: porter}
)";
    std::ofstream{root / "world.yaml"} << R"(signs: {tower: 钟楼}
greetings: {Merchant: 瞧瞧, Host: 进来坐, Traveller: 赶路吗, Farmer: 当心}
resident: '{role}·{name}'
roles: {smith: 铁匠, porter: 脚夫}
names: {'42': 罗恩}
)";
    std::filesystem::copy_file(fixtures / "dialogs/unicode/dialog.yaml", root / "dialog.yaml");
    {
        std::ofstream items{root / "items.yaml"};
        for (auto const *item : lc1::game::resources)
            items << "'" << item->keyid << "': Item " << item->keyid << '\n';
    }
    auto const file = root / "dialogs/greeting.yaml";
    std::filesystem::copy_file(fixtures / "dialogs/unicode/greeting-text.yaml", file);
    lc1::DialogPresentation const messages{catalog, root};
    auto const &codepoints = messages.codepoints();
    check(messages.names().greeting(lc1::Greeting::Merchant) == "瞧瞧",
          "the overhead greeting uses the selected language");
    for (auto const codepoint : std::u32string_view{U"你好，。继续牛逼再见瞧"})
        check(std::ranges::find(codepoints, codepoint) != codepoints.end(),
              "catalog includes Unicode from all nodes and choices");
    lc1::DialogLine line{};
    line.dialog_id = "greeting";
    line.node_id = "greeting";
    line.talker_name = "{target_name}";
    line.target_name = "小李";
    check(messages.speech(line) == "你好，{target_name}。" &&
              messages.response(line, "chat") == "小李，继续",
          "names expand once in speech and choices");
    line.choice_id = "chat";
    check(messages.speech(line) == "小李，继续", "selected answer becomes speech");
    line.choice_id.clear();
    line.talker_id = lc1::CharacterId{41};
    line.talker_name = "Smith";
    line.target_id = lc1::CharacterId{42};
    line.target_name = "Porter Ron";
    check(messages.speech(line) == "你好，铁匠。" &&
              messages.response(line, "chat") == "脚夫·罗恩，继续",
          "dialogue uses localized roles and given names");
    line.talker_name = "Custom {name}";
    line.target_id = lc1::CharacterId{43};
    check(messages.speech(line) == "你好，Custom {name}。" &&
              messages.response(line, "chat") == "Porter Ron，继续",
          "renamed characters and unrelated IDs retain literal names");
    check(messages.names().sign("tower") == "钟楼" && codepoints.contains(U'钟') &&
              codepoints.contains(U'罗'),
          "world labels and resident names are in the atlas before rendering");
    for (auto const *bad : {"{unknown}", "Hello }", "{target_name", ""}) {
        std::ofstream{file}
            << "greeting:\n  text: '" << bad
            << "'\n  choices: {chat: ok}\nnews:\n  text: hello\n  choices: {goodbye: bye}\n";
        rejects([&] { lc1::DialogPresentation invalid{catalog, root}; },
                "invalid placeholders and empty text are rejected");
    }
    std::ofstream{file} << "greeting:\n  text: hello\n  choices: {wrong: ok}\nnews:\n  text: "
                           "hello\n  choices: {goodbye: bye}\n";
    rejects([&] { lc1::DialogPresentation invalid{catalog, root}; },
            "choice IDs must match the script");
    std::filesystem::remove_all(base);
}

void benchmark(std::filesystem::path const &path)
{
    auto continent = lc1::Continent{{
        .origin = {-4096.0F, -4096.0F},
        .tile_size = 4096.0F,
        .tiles = std::vector(2, std::vector<lc1::TileData>(2)),
        .spawn = {0.0F, 0.0F, 0.0F},
        .patches = {},
        .blocks = {},
        .regions = {{lc1::RegionId{1}, "Plain", lc1::RegionType::Plain}},
        .locations = {},
        .roads = {},
    }};
    lc1::Faction faction{1, "Faction"};
    lc1::DialogSystem system{path};
    lc1::Party party{1, faction.keyid()};
    std::vector<std::unique_ptr<lc1::Character>> characters;
    std::vector<lc1::Character *> roster;
    for (std::uint32_t i = 0; i < 512; ++i) {
        characters.push_back(std::make_unique<lc1::Character>(
            continent,
            lc1::scene::Transform{.position = {static_cast<float>(i % 32) * 10.0F, 0.0F,
                                               static_cast<float>(i / 32) * 10.0F}},
            config(i + 1, "NPC", party)));
        roster.push_back(characters.back().get());
    }
    system.update(8.0F, {}, {});
    auto const start = std::chrono::steady_clock::now();
    for (int i = 0; i < 120; ++i)
        system.update(1.0F / 60.0F, roster, {});
    auto const seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "512 separated NPCs, 120 updates: " << seconds * 1000.0 << " ms total, "
              << seconds * 1000.0 / 120.0 << " ms/update\n";
}

} // namespace tests

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::cerr << "usage: lc1_dialog_tests <catalog> [--validate|--benchmark|--case NAME]\n";
        return EXIT_FAILURE;
    }
    auto const path = std::filesystem::path{argv[1]};
    if (argc == 3 && std::string_view{argv[2]} == "--validate")
        return tests::run_case("runtime_dialog_data", [&] {
            lc1::DialogCatalog catalog{path};
            for (auto language : {lc1::Language::English, lc1::Language::SimplifiedChinese})
                lc1::DialogPresentation{catalog, lc1::locale_path(language)};
        });
    if (argc == 3 && std::string_view{argv[2]} == "--benchmark")
        return tests::run_case("benchmark", [&] { tests::benchmark(path); });
    return tests::run(tests::cases, argc - 1, argv + 1, path);
}
