#include "lc1/game/dialog/dialog.hpp"
#include "character-input.hpp"
#include "character-lookup.hpp"
#include "character/fixture.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/world/world-save.hpp"
#include "support/dialog-choice.hpp"
#include "support/fixtures.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <limits>
#include <utility>

namespace tests {
void dialog_script_validation()
{
    auto const path = fixtures / "dialogs/recruit.yaml";
    auto const script = lc1::DialogScript::load(path);
    auto invalid = [&](auto change, std::string_view message) {
        auto copy = script;
        change(copy);
        rejects([&] { copy.validate(); }, message);
    };
    invalid([](auto &s) { s.version = 2; }, "unsupported script version is rejected");
    invalid([](auto &s) { s.nodes[0].choices[0].action = lc1::DialogAction::Craft; },
            "Craft requires a recipe ID");
    invalid(
        [](auto &s) {
            s.nodes[0].choices[0].action = lc1::DialogAction::Craft;
            s.nodes[0].choices[0].recipe = "missing_recipe";
        },
        "unknown recipe IDs fail at script validation");

    invalid([](auto &s) { s.entry = "missing"; }, "missing entry is rejected");
    invalid([](auto &s) { s.nodes.push_back(s.nodes.front()); }, "duplicate nodes are rejected");
    invalid([](auto &s) { s.nodes[0].id = "end"; }, "end is a reserved node id");
    invalid([](auto &s) { s.nodes[0].choices[0].next = "missing"; },
            "dangling transitions are rejected");
    invalid([](auto &s) { s.nodes[0].choices[1].id = s.nodes[0].choices[0].id; },
            "duplicate choice ids are rejected");
    invalid([](auto &s) { s.nodes[0].choices.resize(1); },
            "a node needs an always available fallback");
    invalid([](auto &s) { s.nodes[0].choices.clear(); }, "empty choices are rejected");
    invalid([](auto &s) { s.nodes[0].choices.resize(5); }, "five choices are rejected");

    struct TemporaryFile {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("lc1-dialog-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".yaml");

        ~TemporaryFile()
        {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } temporary;

    auto input = std::ifstream{path};
    std::string const original{std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{}};
    auto malformed = [&](std::string text, std::string_view message) {
        {
            auto output = std::ofstream{temporary.path};
            output << text;
        }
        rejects([&] { lc1::DialogScript::load(temporary.path); }, message);
    };
    malformed(original + "unexpected: true\n", "unknown YAML fields are rejected");
    auto replaced = [&](std::string_view from, std::string_view to) {
        auto text = original;
        auto const at = text.find(from);
        check(at != std::string::npos, "test replacement exists in script");
        text.replace(at, from.size(), to);
        return text;
    };
    malformed(replaced("condition: CanRecruit", "condition: Unknown"),
              "unknown condition names are rejected");
    malformed(replaced("action: Recruit", "action: Unknown"), "unknown action names are rejected");
    malformed(replaced("        action: Recruit\n", ""), "missing fields are rejected");
    malformed(replaced("        action: Recruit", "        typo: Recruit"),
              "nested unknown fields are rejected");
    malformed("nodes: [", "malformed YAML is rejected");
    rejects([&] { lc1::DialogScript::load(temporary.path / "missing"); },
            "missing files are rejected");
}

// Finish the spoken response so assertions can inspect the following node.
void choose(lc1::Dialog &dialog, lc1::Character &character, int index)
{
    dialog.respond(character, index);
    if (dialog.displaying_response())
        dialog.update(1.5F, false, 1.5F);
}

void companion_orders()
{
    auto const world = make_world();
    lc1::Faction faction{1, "Faction"};
    lc1::DialogSystem dialogs{dialog_catalog};
    lc1::Party party{1, faction.keyid()};
    lc1::Party other{2, faction.keyid()};
    auto config = [](std::uint32_t id, lc1::Party &owner) {
        return lc1::CharacterInit{.keyid = id,
                                  .name = "Character",
                                  .gender = lc1::Gender::Male,
                                  .age = 18,
                                  .party = &owner,
                                  .level = 1,
                                  .equipment = {},
                                  .main_hand = nullptr};
    };
    lc1::Character leader{world, {.position = {0, 0, 0}}, config(1, party)};
    lc1::Character member{world, {.position = {-8, 0, 0}}, config(2, party)};
    lc1::Character captive{world, {.position = {-6, 0, 0}}, config(3, party)};
    lc1::Character stranger{world, {.position = {-4, 0, 0}}, config(4, other)};
    lc1::Character far_leader{world, {.position = {10, 0, 0}}, config(5, party)};
    auto const characters = character_lookup({&leader, &member, &captive, &stranger, &far_leader});
    lc1::AiContext ai_context{dialogs, characters};
    lc1::IdleAiCharacterController far_ai{ai_context};
    far_leader.set_controller(&far_ai);
    party.restore_roster(&leader, {&member, &far_leader}, {&captive});
    check(!party.can_manage_equipment(leader.id(), captive.id(), false),
          "captives are outside the leader's equipment authority");
    other.restore_roster(&stranger, {}, {});
    check(!party.can_command(member, leader) && !party.can_command(leader, captive) &&
              !party.can_command(leader, stranger) && !party.can_command(leader, leader),
          "commands require a leader and an ordinary member of the same party");
    rejects([&] { party.command(member, leader, lc1::CompanionOrder::Follow); },
            "members cannot command their leader");
    rejects([&] { party.command(leader, captive, lc1::CompanionOrder::Follow); },
            "captives cannot receive orders");
    rejects([&] { party.command(leader, member, lc1::CompanionOrder::None); },
            "orders cannot re-enable a discarded patrol");
    lc1::DemoAiCharacterController member_ai{
        ai_context, std::array{&leader},
        std::vector<lc1::Waypoint>{{.position = {-8, 0, 0}}, {.position = {-12, 0, 0}}}, 0.5F};
    member.set_controller(&member_ai);
    auto *const member_controller = member.controller();
    party.command(leader, member, lc1::CompanionOrder::Follow);
    check(member.controller() == member_controller &&
              member.ai_controller()->companion_order() == lc1::CompanionOrder::Follow,
          "following changes the existing patrol controller without replacing it");
    auto step = [&](lc1::Character &character, float delta_seconds) {
        character.update(delta_seconds, world);
    };
    step(member, 0.1F);
    check(member.moving() && member.horizontal_speed() < member.run_speed(),
          "a follower accelerates from rest");
    for (int i = 0; i < 4; ++i)
        step(member, .1F);
    check(member.running() && member.position().x > -8.0F + member.walk_speed() * .1F,
          "distant followers run faster than walking");
    step(member, (-member.position().x - 4.F) / member.run_speed());
    check(member.running() && -member.position().x < 5 && -member.position().x > 3,
          "a running follower keeps pace through the transition band");
    step(member, 1.2F / member.run_speed());
    check(member.running(), "a follower does not immediately switch back to walking");
    step(member, .1F);
    check(!member.running() && member.moving(), "a nearby follower walks the last stretch");
    for (int i = 0; i < 100; ++i)
        step(member, 0.1F);
    check(near(member.position(), {-2, 0, 0}), "followers stop at two metres without overshooting");
    auto const stopped = member.position();
    step(member, 10.0F);
    check(near(member.position(), stopped), "a long frame does not move a settled follower");
    party.command(leader, member, lc1::CompanionOrder::Wait);
    leader.move(world, {-4, 0, 0});
    step(member, 0.1F);
    check(near(member.position(), stopped), "waiting members stay when their leader moves");
    member.request_jump();
    step(member, 0.1F);
    check(!member.on_ground(), "waiting preserves gravity and jumping");
    for (int i = 0; i < 30; ++i)
        step(member, 0.1F);
    check(member.on_ground(), "waiting members still land");
    party.command(leader, member, lc1::CompanionOrder::Follow);
    party.change_leader(characters, far_leader.id());
    for (int i = 0; i < 100; ++i)
        step(member, 0.1F);
    check(member.position().x <= 4.701F && member.position().x > 4.6F,
          "following obeys collision and cannot cross a wall without a path");
    auto const saved = lc1::serialize_character(member);
    check(saved.companion_order == lc1::CompanionOrder::Follow && !saved.patrol,
          "a follow order is serialized independently of the patrol controller");
    party.change_leader(characters, leader.id());
    party.command(leader, member, lc1::CompanionOrder::Wait);
    check(lc1::serialize_character(member).companion_order == lc1::CompanionOrder::Wait,
          "wait is distinguishable from a stopped patrol");

    auto const script = lc1::DialogScript::load(fixtures / "dialogs/companion.yaml");
    lc1::Dialog dialog{script};
    check(dialog.start(leader, member), "leaders can talk to their members");
    dialog.respond(leader, response_index(dialog, "follow"));
    check(member.companion_order() == lc1::CompanionOrder::Follow && dialog.displaying_response(),
          "the authored follow response issues an order");
    dialog.update(1.5F, false, 1.5F);
    check(!dialog.target(), "a companion command closes after displaying the response");
    dialog.start(leader, member);
    dialog.respond(leader, response_index(dialog, "wait"));
    check(member.companion_order() == lc1::CompanionOrder::Wait,
          "the authored wait response issues an order");
    dialog.update(1.5F, false, 1.5F);
    dialog.start(leader, member);
    party.change_leader(characters, far_leader.id());
    dialog.respond(leader, response_index(dialog, "follow"));
    check(member.companion_order() == lc1::CompanionOrder::Wait && !dialog.displaying_response(),
          "stale command choices recheck authority before changing orders");
    check(dialog.response_count() == 2,
          "unauthorized speakers see chat and goodbye without command choices");
    party.command(far_leader, member, lc1::CompanionOrder::Follow);
    party.change_leader(characters, member.id());
    check(party.leader() == member.id() && member.controller() == member_controller &&
              member.companion_order() == lc1::CompanionOrder::None &&
              party.has_member(far_leader.id()) && !party.has_member(member.id()),
          "promotion demotes the previous leader and clears the new leader's follow order");
    auto *const far_controller = far_leader.controller();
    party.command(member, far_leader, lc1::CompanionOrder::Follow);
    party.change_leader(characters, std::nullopt);
    check(!party.leader() && far_leader.controller() == far_controller &&
              party.has_member(member.id()) &&
              far_leader.companion_order() == lc1::CompanionOrder::None,
          "clearing leadership retains members without unrestorable companion orders");
}

void recruitment_dialog()
{
    auto const world = make_world();
    lc1::Faction faction{1, "Faction"};
    lc1::DialogSystem dialogs{dialog_catalog};
    lc1::Party party{1, faction.keyid()};
    lc1::Party other{2, faction.keyid()};
    auto const config = [](std::uint32_t keyid, std::string_view name, lc1::Party &owner) {
        return lc1::CharacterInit{.keyid = keyid,
                                  .name = std::string{name},
                                  .gender = lc1::Gender::Male,
                                  .age = 18,
                                  .party = &owner,
                                  .level = 1,
                                  .equipment = {},
                                  .main_hand = nullptr};
    };
    lc1::Character player{world, {.position = world.spawn()}, config(1, "Player", party)};
    lc1::Character npc{world, {.position = world.spawn()}, config(2, "Recruit", party)};
    lc1::Character stranger{world, {.position = world.spawn()}, config(3, "Stranger", other)};
    auto volunteer = [&](std::uint32_t id, std::string_view name) {
        auto init = config(id, name, other);
        init.recruitment.type = lc1::ServiceType::Volunteer;
        return init;
    };
    lc1::Character outsider{world, {.position = world.spawn()}, volunteer(4, "Outsider")};
    lc1::Character captive{world, {.position = world.spawn()}, config(5, "Captive", other)};
    lc1::Character reordered_recruit{
        world, {.position = world.spawn()}, volunteer(6, "New recruit")};
    auto const characters =
        character_lookup({&player, &npc, &stranger, &outsider, &captive, &reordered_recruit});
    party.restore_roster(&player, {}, {&npc});
    rejects([&] { party.restore_roster(nullptr, {}, {}); },
            "assembly cannot overwrite a live roster");
    rejects([&] { party.change_leader(characters, npc.id()); }, "a captive cannot become leader");
    lc1::AiContext ai_context{dialogs, characters};
    std::vector<std::unique_ptr<lc1::CharacterController>> controllers;
    for (auto *character : {&outsider, &reordered_recruit}) {
        auto &controller =
            controllers.emplace_back(std::make_unique<lc1::IdleAiCharacterController>(ai_context));
        character->set_controller(controller.get());
    }
    other.restore_roster(&stranger, {&outsider, &reordered_recruit}, {&captive});
    lc1::DemoAiCharacterController npc_ai{ai_context, std::array{&player},
                                          std::vector<lc1::Waypoint>{{.position = world.spawn()}},
                                          0.5F};
    npc.set_controller(&npc_ai);

    // Exercise authored transitions and reordered choices before changing party state.
    auto script = lc1::DialogScript::load(fixtures / "dialogs/recruit.yaml");
    script.nodes.resize(1);
    script.nodes[0].choices[0].id = "recruit";
    script.nodes[0].choices[0].action = lc1::DialogAction::Recruit;
    script.nodes[0].choices[0].next = "end";
    auto follow_up = script.nodes.front();
    follow_up.id = "details";
    std::ranges::reverse(follow_up.choices);
    script.nodes.push_back(std::move(follow_up));
    script.nodes[0].choices.insert(script.nodes[0].choices.begin(),
                                   {.id = "details",
                                    .condition = lc1::DialogCondition::Always,
                                    .action = lc1::DialogAction::None,
                                    .recruiter = lc1::DialogRole::Talker,
                                    .npc_priority = 0,
                                    .next = "details"});
    lc1::Dialog branching{script};
    branching.start(player, npc);
    check(branching.response_id(0) == "details" && branching.response_id(99).empty(),
          "visible choices retain stable ids and invalid indices are empty");
    choose(branching, player, 0);
    check(branching.current_node_id() == "details" &&
              branching.line("recruit").talker_name == "Player" &&
              branching.response_id(0) == "goodbye" && branching.response_id(1) == "recruit",
          "a choice jumps to its authored node and preserves authored choice order");
    choose(branching, player, 0);
    check(!branching.target() && branching.current_node_id().empty(),
          "goodbye in the first position does not recruit");

    auto const recruitment_script = lc1::DialogScript::load(fixtures / "dialogs/recruit.yaml");
    lc1::Dialog dialog{recruitment_script};
    dialog.start(player, npc);
    check(dialog.target() == &npc && dialog.response_count() == 2,
          "an own captive offers recruitment and goodbye");
    choose(dialog, player, -1);
    choose(dialog, player, 2);
    choose(dialog, stranger, 0);
    check(party.members().empty() && dialog.target() == &npc,
          "invalid choices and other talkers cannot recruit or close the conversation");
    choose(dialog, player, 1);
    check(!dialog.target() && dialog.response_count() == 0 &&
              dialog.line("recruit").node_id.empty() && party.captives().size() == 1 &&
              npc.controller(),
          "goodbye clears all dialogue state without changing the NPC");

    dialog.start(player, npc);
    auto const bindings = lc1::default_game_bindings();
    lc1::GameInputRouter router{bindings, lc1::GameInputContext::Dialog};
    lc1::InputState input;
    input.on_key(lc1::Key::Digit1, true);
    router.update(input);
    check(router.pressed(lc1::GameAction::DialogResponse0), "key 1 selects the first response");
    if (router.pressed(lc1::GameAction::DialogResponse0))
        choose(dialog, player, 0);
    check(dialog.current_node_id() == "offer" && party.members().empty() &&
              party.captives().size() == 1,
          "an invitation advances to confirmation without recruiting");
    choose(dialog, player, 1);
    check(dialog.current_node_id() == "greeting" && party.members().empty(),
          "the player can return to the previous round without recruiting");
    choose(dialog, player, 0);
    choose(dialog, player, 0);
    check(dialog.current_node_id() == "joined" && party.members().size() == 1 &&
              party.members().front() == npc.id() && party.captives().empty() &&
              npc.party() == &party && npc.controller() &&
              npc.companion_order() == lc1::CompanionOrder::Follow,
          "recruiting releases an own captive, adds membership and stops the old patrol");
    check(dialog.response_count() == 1 && dialog.response_id(0) == "goodbye",
          "successful recruitment advances to an acknowledgement round");
    choose(dialog, player, 0);
    check(!dialog.target(), "the final response closes the multi-round dialogue");
    choose(dialog, player, 0);
    dialog.start(player, npc);
    check(dialog.response_count() == 1, "an existing companion only offers goodbye");
    choose(dialog, player, 0);
    check(party.members().size() == 1, "repeated responses cannot duplicate membership");
    rejects([&] { party.recruit(player, npc); }, "duplicate recruitment is rejected");
    check(!party.can_recruit(player, player) && !party.can_recruit(player, stranger) &&
              !party.can_recruit(npc, stranger),
          "self, foreign leaders and nonleader recruiters cannot recruit");

    check(party.can_recruit(player, outsider), "an explicitly available volunteer can join");
    dialog.start(player, outsider);
    choose(dialog, player, 0);
    party.recruit(player, outsider);
    choose(dialog, player, 0);
    check(dialog.target() == &outsider && dialog.response_count() == 2 &&
              dialog.current_node_id() == "offer" && party.members().size() == 2 &&
              other.members().size() == 1 && other.members().front() == reordered_recruit.id() &&
              outsider.party() == &party && other.leader() == stranger.id(),
          "stale choices refresh without a second transfer and preserve the source leader");
    choose(dialog, player, 1);
    check(!dialog.target(), "a stale confirmation can still exit the dialogue");

    auto const roster = lc1::serialize_party(party);
    auto const saved_npc = lc1::serialize_character(npc);
    auto const saved_state = lc1::serialize_character(npc);
    check(roster.leader == 1 && roster.members.size() == 2 &&
              !std::ranges::contains(roster.members, 1U) && roster.captives.empty() &&
              saved_npc.party == 1 && !saved_state.patrol && near(saved_state.x, npc.position().x),
          "serialization retains recruitment, a separate leader and the stopped patrol");

    rejects([&] { party.recruit(player, captive); }, "foreign captives cannot be recruited");
    check(captive.party() == &other && other.captives().size() == 1 && party.members().size() == 2,
          "a rejected transfer leaves both parties unchanged");

    // Always does not bypass the action's own eligibility check.
    auto reordered_script = script;
    reordered_script.nodes[1].choices[1].condition = lc1::DialogCondition::Always;
    lc1::Dialog reordered{reordered_script};
    reordered.start(player, reordered_recruit);
    choose(reordered, player, 0);
    choose(reordered, player, 1);
    check(!reordered.target() && reordered_recruit.party() == &party,
          "recruitment executes by authored action rather than visible index");
    reordered.start(player, reordered_recruit);
    choose(reordered, player, 0);
    check(reordered.response_count() == 1 && reordered.response_id(0) == "goodbye",
          "an Always recruit choice still checks gameplay eligibility");
    reordered.clear();

    dialog.start(player, player);
    check(!dialog.target(), "self conversation is ignored");

    input.begin_frame();
    input.on_key(lc1::Key::Digit2, true);
    router.update(input, lc1::active_input_contexts({.menu = true}).view());
    check(!router.pressed(lc1::GameAction::DialogResponse1), "UI context gates response input");
    router.update(input);
    check(router.pressed(lc1::GameAction::DialogResponse1), "key 2 selects the second response");
}
} // namespace tests
