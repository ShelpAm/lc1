#include "lc1/game/session/save.hpp"

#include "lc1/error.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include <rfl/yaml.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

void check(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error{std::string{message}};
}

// CTest runs from tests/fixtures, independently of the editable runtime saves.
std::filesystem::path seed_directory()
{
    auto const directory = std::filesystem::current_path() / "saves/01";
    if (!std::filesystem::exists(directory / "session.yaml"))
        throw std::runtime_error{"run this test from tests/fixtures: " + directory.string()};
    return directory;
}

// A scratch save directory holding the seed world files, so a test can replace any one of
// them and still load a complete save.
class ScratchSave {
  public:
    explicit ScratchSave(std::string_view name)
    {
        directory_ = std::filesystem::temp_directory_path() /
                     std::format("lc1-save-tests-{}-{:p}", name, static_cast<void const *>(this));
        std::filesystem::remove_all(directory_);
        std::filesystem::copy(seed_directory(), directory_);
    }

    ~ScratchSave()
    {
        // A destructor must not throw, so a cleanup failure is cosmetic.
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    // Rewrites or removes one save file. An empty content removes it, so a test can prove
    // that a save is only complete when every file is there.
    void write(std::string_view file, std::string_view content)
    {
        auto const path = directory_ / file;
        if (content.empty()) {
            std::filesystem::remove(path);
            return;
        }
        auto stream = std::ofstream{path};
        stream << content;
        if (!stream)
            throw std::runtime_error{"cannot write " + path.string()};
    }

    // Patches one spot in a copied seed file, so a fixture stays the seed world plus exactly
    // the defect under test. An unmatched needle means the seed changed and the test can no
    // longer claim to test what it says.
    void patch(std::string_view file, std::string_view needle, std::string_view replacement)
    {
        auto const path = directory_ / file;
        auto stream = std::ifstream{path};
        auto content = std::string{std::istreambuf_iterator<char>{stream}, {}};
        auto const at = content.find(needle);
        if (at == std::string::npos)
            throw std::runtime_error{
                std::format("{} does not contain \"{}\"", path.string(), needle)};
        content.replace(at, needle.size(), replacement);
        write(file, content);
    }

    std::filesystem::path const &directory() const { return directory_; }

  private:
    std::filesystem::path directory_;
};

// A save that the loader must reject with our own diagnostic. A rejection is not enough:
// a parse library complaining about the same file would pass a bare "did it throw" check
// while the rule under test never ran, so the expected message is part of the test.
// The rejection check on an already prepared save directory.
void check_rejected_in(ScratchSave &scratch, std::string_view expected)
{
    std::string message;
    try {
        lc1::Save const save{scratch.directory()};
    }
    catch (lc1::Error const &error) {
        message = error.what();
    }
    check(message.contains(expected), std::format("{} must report \"{}\", got \"{}\"",
                                                  scratch.directory().string(), expected, message));
}

// Writes one file into a fresh scratch save, then applies the same check.
void check_rejected(std::string_view name, std::string_view file, std::string_view content,
                    std::string_view expected)
{
    ScratchSave scratch{name};
    scratch.write(file, content);
    check_rejected_in(scratch, expected);
}

void seed_names_the_player()
{
    lc1::Save const save{seed_directory()};
    check(save.characters().contains(save.player(lc1::PlayerId{1})),
          "the seed player must be a character record");
    check(save.characters().at(save.player(lc1::PlayerId{1})).name == "player",
          "the seed save is played as the player record");
    check(save.has_example(), "the seed save has an AI demonstration");
    check(save.characters().contains(save.example()),
          "the seed example must be a character record");
    check(save.example() != save.player(lc1::PlayerId{1}), "the example must not be the player");
}

void an_existing_character_can_be_the_player()
{
    ScratchSave scratch{"any-character"};
    scratch.write("session.yaml", "players: [{keyid: 1, character: 100024}]\nexample: 0\n");
    scratch.patch("characters.yaml", "patrol: true", "patrol: false");
    lc1::Save const save{scratch.directory()};
    check(save.player(lc1::PlayerId{1}) == 100024, "the player keyid comes from the session file");
    check(!save.has_example(), "example 0 means the save has no AI demonstration");
}

// The session decides who the player is; no keyid has to be special for this to work.
void a_save_without_an_example_loads()
{
    ScratchSave scratch{"no-example"};
    scratch.write("session.yaml", "players: [{keyid: 1, character: 100024}]\nexample: 0\n");
    scratch.patch("characters.yaml", "patrol: true", "patrol: false");
    lc1::Save const save{scratch.directory()};
    check(save.player(lc1::PlayerId{1}) == 100024 && !save.has_example(),
          "an omitted example is not required");
}

void multiple_player_bindings()
{
    ScratchSave scratch{"players"};
    scratch.write(
        "session.yaml",
        "players: [{keyid: 17, character: 1}, {keyid: 29, character: 100024}]\nexample: 2\n");
    lc1::Save save{scratch.directory()};
    check(save.players().size() == 2 && save.player(lc1::PlayerId{17}) == 1 &&
              save.player(lc1::PlayerId{29}) == 100024,
          "player identity is independent of character identity");
    lc1::GameWorld world{save, "dialogs/catalog.yaml"};
    lc1::Save::write(scratch.directory(), world.snapshot());
    lc1::Save restored{scratch.directory()};
    check(restored.players().size() == 2 && restored.player(lc1::PlayerId{29}) == 100024,
          "checkpoint round trip preserves every player binding");
    scratch.write(
        "session.yaml",
        "players: [{keyid: 17, character: 1}, {keyid: 17, character: 100024}]\nexample: 2\n");
    check_rejected_in(scratch, "player keyid must be nonzero and unique");
    scratch.write("session.yaml",
                  "players: [{keyid: 17, character: 1}, {keyid: 29, character: 1}]\nexample: 2\n");
    check_rejected_in(scratch, "character 1 has multiple players");
    scratch.write("session.yaml", "players: []\nexample: 2\n");
    lc1::GameWorld npc_world{lc1::Save{scratch.directory()}, "dialogs/catalog.yaml"};
    npc_world.update(0.1F, {});
    check(npc_world.players().empty() && lc1::capture_world(npc_world).players.empty(),
          "world simulation and snapshots support no connected local player");
}

void invalid_sessions_are_rejected()
{
    // The expected substrings are the diagnostics save.cpp prints, or the parser's message
    // where the record itself is malformed: a bare "did it throw" check would also pass if
    // the rule under test never ran.
    check_rejected("missing-player", "session.yaml", "example: 2\n",
                   "Field named 'players' not found");
    check_rejected("zero-player", "session.yaml",
                   "players: [{keyid: 0, character: 1}]\nexample: 2\n",
                   "player keyid must be nonzero and unique");
    check_rejected("unknown-player", "session.yaml",
                   "players: [{keyid: 1, character: 4711}]\nexample: 2\n",
                   "player binding refers to unknown character 4711");
    check_rejected("unknown-example", "session.yaml",
                   "players: [{keyid: 1, character: 1}]\nexample: 4711\n",
                   "session example refers to unknown character 4711");
    ScratchSave controlled_example{"example-is-player"};
    controlled_example.write("session.yaml", "players: [{keyid: 1, character: 1}]\nexample: 1\n");
    check(lc1::Save{controlled_example.directory()}.player(lc1::PlayerId{1}) == 1,
          "the demonstration character may be player-controlled");
    check_rejected("sequence-session", "session.yaml",
                   "- player: 1\n  example: 2\n- player: 2\n  example: 0\n",
                   "cannot read save file");
    check_rejected("missing-session-file", "session.yaml", "", "cannot open save file");
}

// The session file is only one reference holder: the world files must keep their own
// guarantees, and all of them fail before any runtime object exists.
void dangling_world_references_are_rejected()
{
    check_rejected("party-unknown-member", "parties.yaml",
                   "- keyid: 1\n  faction: 1\n  leader: 1\n  members: [2, 4711]\n"
                   "  captives: []\n"
                   "- keyid: 3\n  faction: 1\n  leader: 100024\n"
                   "  members: [100025, 100026, 100027, 100028]\n  captives: []\n",
                   "party 1 member refers to unknown character 4711");

    // Each of these patched saves keeps every other reference resolvable, so only the rule
    // under test can reject it.
    ScratchSave unknown_party{"character-unknown-party"};
    unknown_party.patch("characters.yaml", "  party: 1\n", "  party: 4711\n");
    check_rejected_in(unknown_party, "character 1 refers to unknown party 4711");

    ScratchSave duplicate{"duplicate-character"};
    duplicate.patch("characters.yaml", "- keyid: 100028", "- keyid: 1");
    check_rejected_in(duplicate, "duplicate character keyid 1");
}

lc1::SerializedWorld checkpoint_data()
{
    auto data = lc1::Save{seed_directory()}.data();
    for (auto &character : data.characters) {
        character.x = 1.0F;
        character.y = 0.0F;
        character.z = 2.0F;
        character.body_yaw = 35.0F;
        character.look_yaw = 10.0F;
        character.look_pitch = -20.0F;
        character.patrol = character.keyid == data.session.example;
        character.bag.clear();
    }
    return data;
}

template <typename Function> void rejects_write(Function &&function, std::string_view expected)
{
    std::string message;
    try {
        function();
    }
    catch (lc1::Error const &error) {
        message = error.what();
    }
    check(message.contains(expected), std::format("expected '{}', got '{}'", expected, message));
}

void saved_files_remain_editable()
{
    ScratchSave scratch{"editable-records"};
    lc1::Save const authored{seed_directory()};
    lc1::GameWorld world{authored, "dialogs/catalog.yaml"};
    lc1::Save::write(scratch.directory(), world.snapshot());
    check(rfl::yaml::write(authored.data()) ==
              rfl::yaml::write(lc1::Save{scratch.directory()}.data()),
          "initial character records restore every field without implicit state changes");
    auto const data = checkpoint_data();
    lc1::Save::write(scratch.directory(), data);
    check(!std::filesystem::exists(scratch.directory() / "checkpoint.yaml") &&
              !std::filesystem::exists(scratch.directory() / "world.yaml") &&
              !std::filesystem::exists(scratch.directory() / "states.yaml"),
          "saving only writes the responsibility-specific files");
    scratch.patch("characters.yaml", "name: player", "name: edited");
    lc1::Save const edited{scratch.directory()};
    check(edited.characters().at(1).name == "edited" && edited.characters().at(1).x == 1.0F,
          "character identity and state are editable in the same record");
    scratch.patch("characters.yaml", "  x:", "  missing_x:");
    check_rejected_in(scratch, "Field named 'x' not found");
}

void named_save_slots()
{
    ScratchSave scratch{"named-slots"};
    auto const root = scratch.directory() / "collection";
    check(lc1::Save::slots(root).empty(), "a missing collection has no slots");
    auto const data = checkpoint_data();
    auto const alpha = lc1::Save::slot_directory(root, "Alpha");
    auto const beta = lc1::Save::slot_directory(root, "Beta");
    auto const unicode = lc1::Save::slot_directory(root, "旅途");
    lc1::Save::write(beta, data);
    lc1::Save::write(alpha, data);
    lc1::Save::write(unicode, data);
    std::filesystem::create_directories(root / "incomplete");
    auto const invalid_slot = root / " bad";
    std::filesystem::create_directories(invalid_slot);
    std::ofstream{invalid_slot / "characters.yaml"} << "invalid";
    std::filesystem::copy(seed_directory(), root / "Seed");
    check(lc1::Save::slots(root) == std::vector<std::string>{"Alpha", "Beta", "Seed", "旅途"},
          "slots include complete saved and initial data in stable name order");
    check(lc1::Save{unicode}.player(lc1::PlayerId{1}) == data.session.players.front().character,
          "Unicode named saves reload");
    auto changed = data;
    changed.characters.front().x = 8.0F;
    lc1::Save::write(alpha, changed);
    check(lc1::Save{alpha}.characters().at(changed.characters.front().keyid).x == 8.0F,
          "reusing a name replaces its checkpoint");
    check(lc1::Save{beta}.characters().at(data.characters.front().keyid).x == 1.0F,
          "saving one slot leaves another unchanged");
    for (auto const name : {"", ".", "..", "../escape", "nested/name", "nested\\name", "bad:name",
                            " bad", "bad ", "bad.", "bad\nname"})
        rejects_write([&] { lc1::Save::slot_directory(root, name); }, "invalid save name");
    rejects_write([&] { lc1::Save::slot_directory(root, std::string(129, 'x')); },
                  "invalid save name");
    auto const broken = lc1::Save::slot_directory(root, "Broken");
    std::filesystem::copy(seed_directory(), broken);
    std::ofstream{broken / "characters.yaml"} << "invalid";
    auto const slots = lc1::Save::slots(root);
    check(std::ranges::find(slots, "Broken") != slots.end(),
          "broken state files remain visible so loading can report their error");
    rejects_write([&] { lc1::Save invalid{broken}; }, "cannot read save file");
}

void checkpoint_round_trip()
{
    ScratchSave scratch{"checkpoint"};
    auto data = checkpoint_data();
    lc1::Save::write(scratch.directory(), data);
    auto const initial = lc1::Save{scratch.directory()};
    check(initial.characters().at(1).x == 1.0F && initial.characters().at(1).body_yaw == 35.0F &&
              initial.characters().at(1).look_pitch == -20.0F && initial.characters().at(2).patrol,
          "checkpoint restores poses and patrol state");
    check(initial.characters().at(100024).equipment ==
              lc1::Save{seed_directory()}.characters().at(100024).equipment,
          "equipment enum maps survive serialization");

    // Move the player and transfer an ordinary member between two parties.
    auto &player_state = *std::ranges::find(data.characters, 1, &lc1::SerializedCharacter::keyid);
    player_state.x = 12.5F;
    auto &example = *std::ranges::find(data.characters, 2, &lc1::SerializedCharacter::keyid);
    example.patrol = false;
    auto &recruit = *std::ranges::find(data.characters, 100025, &lc1::SerializedCharacter::keyid);
    recruit.base_walk_speed = 8;
    recruit.run_speed_bonus = 6;
    recruit.jump_height = 2;
    recruit.party = 1;
    recruit.name = "Recruit \u4f19\u4f34";
    auto &destination = *std::ranges::find(data.parties, 1, &lc1::SerializedParty::keyid);
    auto &source = *std::ranges::find(data.parties, 3, &lc1::SerializedParty::keyid);
    destination.members.push_back(100025);
    std::erase(source.members, 100025);
    lc1::Save::write(scratch.directory(), data);
    lc1::Save const saved{scratch.directory()};
    check(saved.characters().at(100025).party == 1 &&
              saved.characters().at(100025).name == recruit.name &&
              saved.characters().at(100025).base_walk_speed.value() == 8 &&
              saved.characters().at(100025).run_speed_bonus.value() == 6 &&
              saved.characters().at(100025).jump_height.value() == 2 &&
              std::ranges::contains(saved.parties().at(1).members, 100025U) &&
              !std::ranges::contains(saved.parties().at(3).members, 100025U),
          "replacement checkpoint restores both sides of recruitment and UTF-8 names");
    check(saved.characters().at(1).x == 12.5F && !saved.characters().at(2).patrol,
          "replacement checkpoint keeps movement and the stopped patrol");

    auto &recruit_state =
        *std::ranges::find(data.characters, 100025, &lc1::SerializedCharacter::keyid);
    recruit_state.companion_order = lc1::CompanionOrder::Follow;
    lc1::Save::write(scratch.directory(), data);
    check(lc1::Save{scratch.directory()}.characters().at(100025).companion_order ==
              lc1::CompanionOrder::Follow,
          "follow orders survive a checkpoint round trip");
    recruit_state.companion_order = lc1::CompanionOrder::Wait;
    lc1::Save::write(scratch.directory(), data);
    check(lc1::Save{scratch.directory()}.characters().at(100025).companion_order ==
              lc1::CompanionOrder::Wait,
          "wait orders survive a replacement checkpoint");

    // Abandoned staging is ignored; each committed record file remains directly editable.
    scratch.write("characters.yaml.tmp", "interrupted write");
    check(lc1::Save{scratch.directory()}.characters().at(1).x == 12.5F,
          "committed records win over unfinished staging");

    auto alternate = data;
    alternate.continent = {"prototype", 1};
    lc1::Save::write(scratch.directory(), alternate);
    check(lc1::Save{scratch.directory()}.continent() == alternate.continent,
          "checkpoint preserves the selected continent");
    lc1::Save::write(scratch.directory(), data);

    auto invalid = data;
    invalid.parties.front().members.clear();
    rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); },
                  "is not listed in its party");
    invalid = data;
    invalid.characters.front().companion_order = lc1::CompanionOrder::Follow;
    rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); },
                  "ineligible companion order");
    invalid = data;
    invalid.characters.back().companion_order = static_cast<lc1::CompanionOrder>(999);
    rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); },
                  "invalid companion order");
    invalid = data;
    auto &patrol = *std::ranges::find(invalid.characters, invalid.session.example,
                                      &lc1::SerializedCharacter::keyid);
    patrol.patrol = true;
    patrol.companion_order = lc1::CompanionOrder::Follow;
    rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); },
                  "ineligible companion order");
    invalid = data;
    invalid.characters.front().x = std::numeric_limits<float>::quiet_NaN();
    rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); }, "invalid saved pose");
    check(lc1::Save{scratch.directory()}.characters().at(1).x == 12.5F,
          "validation failure leaves the previous checkpoint readable");

    std::filesystem::remove(scratch.directory() / "characters.yaml.tmp");
    std::filesystem::create_directory(scratch.directory() / "characters.yaml.tmp");
    rejects_write([&] { lc1::Save::write(scratch.directory(), data); }, "cannot open save");
    check(lc1::Save{scratch.directory()}.characters().at(1).x == 12.5F,
          "staging open failure preserves the committed checkpoint");

    // A corrupt committed file is diagnosed, never silently replaced with a fresh world.
    scratch.write("characters.yaml", "broken: [");
    check_rejected_in(scratch, "cannot read save file");
}

void inventory_checkpoints()
{
    ScratchSave scratch{"inventory"};
    auto data = checkpoint_data();
    auto &state = data.characters.front();
    state.bag_capacity = 16000;
    state.bag = {{3, 5}, {1, 20}, {2, 2}, {4, 1}};
    lc1::Save::write(scratch.directory(), data);
    auto const saved = lc1::Save{scratch.directory()}.characters().at(state.keyid);
    check(saved.bag_capacity == 16000 && saved.bag.size() == 4 && saved.bag.front().keyid == 1 &&
              saved.bag.front().quantity == 20,
          "inventory preserves capacity, quantities and canonical order");
    for (auto const &bag : std::vector<std::vector<lc1::SerializedResourceStack>>{
             {{999, 1}},
             {{1, 0}},
             {{1, 1}, {1, 2}},
             {{3, 9}},
             {{3, std::numeric_limits<std::uint32_t>::max()}}}) {
        auto invalid = data;
        invalid.characters.front().bag = bag;
        rejects_write([&] { lc1::Save::write(scratch.directory(), invalid); }, "bag");
        check(lc1::Save{scratch.directory()}.characters().at(state.keyid).bag.size() == 4,
              "invalid inventory leaves the committed checkpoint unchanged");
    }
    // Reader validation is independent of writer validation.
    scratch.patch("characters.yaml", "quantity: 20", "quantity: 0");
    check_rejected_in(scratch, "zero quantity");
    lc1::Save::write(scratch.directory(), data);
    scratch.patch("characters.yaml", "bag_capacity:", "missing_capacity:");
    check_rejected_in(scratch, "bag_capacity");
    lc1::Save::write(scratch.directory(), data);
    scratch.patch("characters.yaml", "bag:", "missing_bag:");
    check_rejected_in(scratch, "bag");
}

void model_configuration_round_trip()
{
    ScratchSave scratch{"models"};
    auto data = checkpoint_data();
    for (auto &state : data.characters)
        state.patrol = false;
    auto const root = std::filesystem::path{__FILE__}.parent_path() / "fixtures";
    std::ifstream character_stream{root / "character-model.yaml"};
    std::ifstream weapon_stream{root / "weapon-model.yaml"};
    auto character = rfl::yaml::read<lc1::ModelConfig, rfl::NoOptionals>(character_stream);
    auto const weapon = rfl::yaml::read<lc1::ModelConfig, rfl::NoOptionals>(weapon_stream);
    check(character && weapon, "model fixtures decode");
    check(character->animation_name(lc1::CharacterAnimation::Action) == "Nod" &&
              character->animation_name(lc1::CharacterAnimation::Sprint).empty(),
          "legacy action binding is available and missing sprint stays unbound");
    character->animation_bindings.value() = {{"Walk", "Idle"}, {"Idle", "Idle"}};
    check(character->animation_name(lc1::CharacterAnimation::Walk) == "Idle" &&
              character->animation_name(lc1::CharacterAnimation::Idle) == "Idle" &&
              character->animation_name(lc1::CharacterAnimation::Action) == "Nod",
          "explicit bindings can reuse asset clips and coexist with legacy slots");
    data.characters.front().model = *character;
    data.characters.front().jump_height = 2;
    data.weapons.front().model = *weapon;
    for (auto &record : data.characters)
        record.main_hand = 0;
    data.characters.front().main_hand = data.weapons.front().keyid;
    lc1::Save::write(scratch.directory(), data);
    lc1::Save const restored{scratch.directory()};
    check(restored.characters().at(data.characters.front().keyid).model.value() == *character &&
              restored.weapons().at(data.weapons.front().keyid).model.value() == *weapon,
          "model hierarchy, animations and material survive checkpoint round trip");
    lc1::GameWorld const world{restored,
                               root.parent_path().parent_path() / "runtime/dialogs/catalog.yaml"};
    auto const snapshot = world.snapshot();
    check(world.characters().front()->jump_height() == 2 &&
              snapshot.characters.front().jump_height.value() == 2,
          "configured jump height reaches runtime physics and survives snapshot capture");
    check(snapshot.characters.front().model.value() == *character &&
              snapshot.weapons.front().model.value() == *weapon,
          "runtime objects retain model configuration for saving without a device");
    check(world.characters().front()->attack_sequence() == 0,
          "headless characters start without attacks");

    data.characters.back().main_hand = data.weapons.front().keyid;
    lc1::Save::write(scratch.directory(), data);
    check(lc1::Save{scratch.directory()}.characters().at(data.characters.back().keyid).main_hand ==
              data.characters.back().main_hand,
          "multiple characters share a weapon definition with independent placements");
    data.characters.back().main_hand = 0;
    data.characters.front().model.value().animation_bindings.value()["UnknownAction"] = "Idle";
    rejects_write([&] { lc1::Save::write(scratch.directory(), data); }, "animation binding");
    data.characters.front().model.value().animation_bindings.value().erase("UnknownAction");
    data.characters.front().model.value().material.value().roughness = -1.0F;
    rejects_write([&] { lc1::Save::write(scratch.directory(), data); }, "invalid PBR");
    check(lc1::Save{scratch.directory()}
                  .characters()
                  .at(data.characters.front().keyid)
                  .model.value() == *character,
          "invalid model configuration preserves the previous checkpoint");
}

void inconsistent_world_records_are_rejected()
{
    ScratchSave zero{"zero-keyid"};
    zero.patch("factions.yaml", "keyid: 1", "keyid: 0");
    check_rejected_in(zero, "faction keyid must be nonzero");
    ScratchSave duplicate{"duplicate-member"};
    duplicate.patch("parties.yaml", "members: [2]", "members: [2, 2]");
    check_rejected_in(duplicate, "duplicate member 2");
    ScratchSave overlap{"member-captive"};
    overlap.patch("parties.yaml", "captives: []", "captives: [2]");
    check_rejected_in(overlap, "both a companion and captive");
    ScratchSave ownership{"wrong-owner"};
    ownership.patch("parties.yaml", "members: [2]", "members: [2, 100025]");
    check_rejected_in(ownership, "belonging to another party");
    ScratchSave leader_member{"leader-in-members"};
    leader_member.patch("parties.yaml", "members: [2]", "members: [1, 2]");
    check_rejected_in(leader_member, "leader 1 must not appear in members");
    ScratchSave unlisted_member{"unlisted-member"};
    unlisted_member.patch("parties.yaml", "members: [2]", "members: []");
    check_rejected_in(unlisted_member, "character 2 is not listed in its party 1");
    ScratchSave unlisted_leader{"unlisted-leader"};
    unlisted_leader.patch("parties.yaml", "leader: 1", "leader: 0");
    check_rejected_in(unlisted_leader, "character 1 is not listed in its party 1");
    // Captives and leaderless parties remain valid when every character is listed.
    ScratchSave captive{"listed-captive"};
    captive.patch("parties.yaml", "members: [2]", "members: []");
    captive.patch("parties.yaml", "captives: []", "captives: [2]");
    check(lc1::Save{captive.directory()}.parties().at(1).captives.size() == 1,
          "a captive counts as a listed party character");
    ScratchSave leaderless{"leaderless"};
    leaderless.patch("parties.yaml", "leader: 1", "leader: 0");
    leaderless.patch("parties.yaml", "members: [2]", "members: [1, 2]");
    check(lc1::Save{leaderless.directory()}.parties().at(1).leader == 0,
          "a fully listed party may have no leader");
    ScratchSave equipment{"equipment-slot"};
    equipment.patch("equipments.yaml", "type: Head", "type: Body");
    check_rejected_in(equipment, "does not match its slot");
    ScratchSave weapon{"weapon-slot"};
    weapon.patch("weapons.yaml", "keyid: 1001", "keyid: 999999");
    check_rejected_in(weapon, "unknown resource");
}

} // namespace

int main(int argc, char **argv)
{
    try {
        if (argc == 2) {
            lc1::Save const save{argv[1]};
            check(save.characters().contains(save.player(lc1::PlayerId{1})),
                  "the runtime player must be a character record");
            std::cout << "runtime save checks passed\n";
            return EXIT_SUCCESS;
        }
        seed_names_the_player();
        check_rejected("unknown-continent", "continent.yaml", "id: missing\nversion: 1\n",
                       "unknown continent id");
        check_rejected("unknown-continent-version", "continent.yaml", "id: present\nversion: 2\n",
                       "unsupported continent");
        check_rejected("missing-continent-version", "continent.yaml", "id: present\n",
                       "cannot read save file");
        an_existing_character_can_be_the_player();
        a_save_without_an_example_loads();
        invalid_sessions_are_rejected();
        multiple_player_bindings();
        dangling_world_references_are_rejected();
        inconsistent_world_records_are_rejected();
        saved_files_remain_editable();
        named_save_slots();
        checkpoint_round_trip();
        inventory_checkpoints();
        model_configuration_round_trip();
        std::cout << "save data checks passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
