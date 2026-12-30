#include "lc1/game/session/save.hpp"
#include "cases.hpp"
#include "support/check.hpp"
#include "support/fixtures.hpp"

#include "lc1/error.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include <rfl/yaml.hpp>

#include <algorithm>
#include <cmath>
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

namespace tests {

// A scratch save directory holding the seed world files, so a test can replace any one of
// them and still load a complete save.
class ScratchSave {
  public:
    explicit ScratchSave(std::string_view name)
    {
        directory_ = std::filesystem::temp_directory_path() /
                     std::format("lc1-save-tests-{}-{:p}", name, static_cast<void const *>(this));
        std::filesystem::remove_all(directory_);
        std::filesystem::copy(fixtures / "saves/01", directory_);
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
    lc1::Save const save{fixtures / "saves/01"};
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
    lc1::GameWorld world{save, dialog_catalog, fixtures};
    lc1::Save::write(scratch.directory(), world.snapshot());
    lc1::Save restored{scratch.directory()};
    check(restored.players().size() == 2 && restored.player(lc1::PlayerId{29}) == 100024,
          "save round trip preserves every player binding");
    scratch.write(
        "session.yaml",
        "players: [{keyid: 17, character: 1}, {keyid: 17, character: 100024}]\nexample: 2\n");
    check_rejected_in(scratch, "player keyid must be nonzero and unique");
    scratch.write("session.yaml",
                  "players: [{keyid: 17, character: 1}, {keyid: 29, character: 1}]\nexample: 2\n");
    check_rejected_in(scratch, "character 1 has multiple players");
    scratch.write("session.yaml", "players: []\nexample: 2\n");
    lc1::GameWorld npc_world{lc1::Save{scratch.directory()}, dialog_catalog, fixtures};
    npc_world.update(0.1F, {});
    check(npc_world.players().empty() && lc1::capture_world(npc_world).players.empty(),
          "world simulation and snapshots support no connected local player");
}

void ambient_patrol_bindings()
{
    using namespace lc1;
    ScratchSave slot{"ambient-patrol"};
    auto people = Save{slot.directory()}.data().characters;
    constexpr CharacterId walker{100025};
    constexpr CharacterId lookalike{100026};
    std::string const old_mesh = "models/characters/runtime/villager.glb";
    auto &new_model =
        std::ranges::find(people, walker.value, &SerializedCharacter::keyid)->model.value();
    auto &other_model =
        std::ranges::find(people, lookalike.value, &SerializedCharacter::keyid)->model.value();
    for (auto &person : people) {
        person.patrol = false;
        if (person.keyid == walker.value) {
            person.patrol = true;
            person.x = -3;
            person.y = 0;
            person.z = 34;
        }
    }
    new_model.path = "models/reskinned.glb";
    other_model.path = old_mesh;
    slot.write("characters.yaml", rfl::yaml::write(people));
    slot.write(
        "session.yaml",
        "players: []\nexample: 0\nambient_patrols: [{character: 100025, route: village_square}]\n");

    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    glm::vec3 const start{-3, 0, 34};
    auto const idle = world.character(lookalike).position();
    check(world.character(walker).position() == start && idle != start,
          "the saved position and assigned route are independent of the mesh");
    for (int tick = 0; tick < 360; ++tick)
        world.update(1.0F / 60, {});
    auto const moved = world.character(walker).position();
    check(glm::distance(moved, start) > 1.0F && world.character(lookalike).position().x == idle.x &&
              world.character(lookalike).position().z == idle.z,
          "only the assigned character follows the ambient route");
    Save::write(slot.directory(), world.snapshot());
    Save const saved{slot.directory()};
    check(saved.ambient_patrols().size() == 1 &&
              saved.ambient_patrols().front().character == walker.value &&
              saved.ambient_patrols().front().route == "village_square" &&
              saved.characters().at(walker.value).patrol,
          "save preserves the active patrol assignment");
    check(saved.characters().at(walker.value).patrol_route.value() == "village_square" &&
              rfl::yaml::write(saved.data().session).find("ambient_patrols") == std::string::npos,
          "legacy assignments migrate to characters and are absent from new session records");
    slot.write(
        "session.yaml",
        "players: []\nexample: 0\nambient_patrols: [{character: 100025, route: different}]\n");
    check_rejected_in(slot, "conflicting patrol routes");
    slot.write("session.yaml", rfl::yaml::write(saved.data().session));
    world.load(saved);
    check(glm::distance(world.character(walker).position(), moved) < 0.001F,
          "save pose takes precedence over patrol spawn");
    auto &member = world.character(walker);
    auto &party = *member.party();
    party.command(world.character(*party.leader()), member, CompanionOrder::Wait);
    party.change_leader([&](CharacterId id) -> Character & { return world.character(id); },
                        std::nullopt);
    auto const resting = member.position();
    for (int tick = 0; tick < 360; ++tick)
        world.update(1.0F / 60, {});
    check(member.position() == resting, "clearing the party order leaves the villager idle");
    Save::write(slot.directory(), world.snapshot());
    Save const stopped{slot.directory()};
    check(stopped.ambient_patrols().size() == 1 &&
              stopped.ambient_patrols().front().route == "village_square" &&
              !stopped.characters().at(walker.value).patrol,
          "stopping an NPC preserves its authored route independently of its behavior");
    world.load(stopped);
    for (int tick = 0; tick < 360; ++tick)
        world.update(1.0F / 60, {});
    check(glm::distance(world.character(walker).position(), resting) < 0.001F,
          "reloading an idle villager must not restart its authored patrol");
    auto const again = world.snapshot();
    check(!std::ranges::find(again.characters, walker.value, &SerializedCharacter::keyid)->patrol,
          "an idle NPC keeps the route inactive on the next save too");
    check(world.remove_npc(walker), "remove the assigned NPC");
    Save::write(slot.directory(), world.snapshot());
    check(Save{slot.directory()}.ambient_patrols().empty(),
          "removing the final assigned NPC persists an explicitly empty binding list");

    slot.write("session.yaml", "players: []\nexample: 0\n");
    Save const unassigned{slot.directory()};
    check(unassigned.ambient_patrols().empty(),
          "a villager model does not implicitly assign a gameplay route");
    world.load(unassigned);
    auto const previous_position = world.character(lookalike).position();
    for (int tick = 0; tick < 360; ++tick)
        world.update(1.0F / 60, {});
    check(glm::distance(world.character(lookalike).position(), previous_position) < 0.001F,
          "a model without a route remains idle after loading");
    auto missing_route = unassigned.data().characters;
    std::ranges::find(missing_route, lookalike.value, &SerializedCharacter::keyid)->patrol = true;
    slot.write("characters.yaml", rfl::yaml::write(missing_route));
    check_rejected_in(slot, "has no assigned patrol route");
    slot.write("characters.yaml", rfl::yaml::write(unassigned.data().characters));
    slot.write("session.yaml", "players: []\nexample: 0\nambient_patrols: []\n");
    check(Save{slot.directory()}.ambient_patrols().empty(),
          "an explicit empty assignment leaves ambient patrols disabled");
    slot.write("session.yaml",
               "players: []\nexample: 0\nambient_patrols: [{character: 100026, route: missing}]\n");
    bool rejected = false;
    try {
        world.load(Save{slot.directory()});
    }
    catch (Error const &error) {
        rejected = std::string_view{error.what()}.contains(
            "unknown ambient patrol 'missing' on continent 'present'");
    }
    check(rejected && world.character(lookalike).position() == previous_position,
          "unknown scenario route is rejected before replacing the current world");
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
    controlled_example.patch("characters.yaml", "patrol: true", "patrol: false");
    controlled_example.write("session.yaml", "players: [{keyid: 1, character: 1}]\nexample: 1\n");
    check(lc1::Save{controlled_example.directory()}.player(lc1::PlayerId{1}) == 1,
          "the demonstration character may be player-controlled");
    check_rejected("sequence-session", "session.yaml",
                   "- player: 1\n  example: 2\n- player: 2\n  example: 0\n",
                   "cannot read save file");
    check_rejected("missing-session-file", "session.yaml", "", "cannot open save file");
    check_rejected(
        "unknown-patroller", "session.yaml",
        "players: []\nexample: 0\nambient_patrols: [{character: 4711, route: village_square}]\n",
        "ambient patrol refers to unknown character 4711");
    check_rejected("duplicate-patroller", "session.yaml",
                   "players: []\nexample: 0\nambient_patrols: [{character: 2, route: a}, "
                   "{character: 2, route: b}]\n",
                   "duplicate ambient patrol for character 2");
    check_rejected("empty-route", "session.yaml",
                   "players: []\nexample: 0\nambient_patrols: [{character: 2, route: ''}]\n",
                   "character 2 has an empty ambient patrol route");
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

lc1::SerializedWorld save_data()
{
    auto data = lc1::Save{fixtures / "saves/01"}.data();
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

void invalid_material_trades()
{
    using namespace lc1;
    ScratchSave slot{"invalid-lots"};
    auto data = save_data();
    auto &campaign = data.session.campaign.emplace();
    campaign.markets.push_back({100025, 0, 0, 0, 0});
    auto &lots = campaign.markets.front().materials.value();
    auto reject = [&] {
        rejects_write([&] { Save::write(slot.directory(), data); }, "invalid material trade");
    };
    for (MaterialTrade lot : {MaterialTrade{12, 0, 2, 1},
                              {12, 1, 2, 0},
                              {12, 1, 1, 2},
                              {1, 1, 1, 1},
                              {1001, 1, 6, 5},
                              {10, 1, 3, 2},
                              {2, 1, 1, 1},
                              {999999, 1, 3, 2}}) {
        lots = {lot};
        reject();
    }
    lots = {{12, 10, 2, 1}, {12, 7, 2, 1}};
    reject();
}

void saved_files_remain_editable()
{
    ScratchSave scratch{"editable-records"};
    lc1::Save const authored{fixtures / "saves/01"};
    lc1::GameWorld world{authored, dialog_catalog, fixtures};
    lc1::Save::write(scratch.directory(), world.snapshot());
    auto expected = authored.data();
    expected.session.construction.value().seed_walls(world.continent(),
                                                     lc1::ConstructionSettings{}.stone_wall);
    expected.session.construction.value().seed_defenses(world.continent(), {});
    check(rfl::yaml::write(expected) == rfl::yaml::write(lc1::Save{scratch.directory()}.data()),
          "the first save preserves all authored fields and installs the initial city walls");
    auto const data = save_data();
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
    auto const data = save_data();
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
    std::filesystem::copy(fixtures / "saves/01", root / "Seed");
    check(lc1::Save::slots(root) == std::vector<std::string>{"Alpha", "Beta", "Seed", "旅途"},
          "slots include complete saved and initial data in stable name order");
    check(lc1::Save{unicode}.player(lc1::PlayerId{1}) == data.session.players.front().character,
          "Unicode named saves reload");
    auto changed = data;
    changed.characters.front().x = 8.0F;
    lc1::Save::write(alpha, changed);
    check(lc1::Save{alpha}.characters().at(changed.characters.front().keyid).x == 8.0F,
          "reusing a name replaces its save");
    check(lc1::Save{beta}.characters().at(data.characters.front().keyid).x == 1.0F,
          "saving one slot leaves another unchanged");
    for (auto const name : {"", ".", "..", "../escape", "nested/name", "nested\\name", "bad:name",
                            " bad", "bad ", "bad.", "bad\nname"})
        rejects_write([&] { lc1::Save::slot_directory(root, name); }, "invalid save name");
    rejects_write([&] { lc1::Save::slot_directory(root, std::string(129, 'x')); },
                  "invalid save name");
    auto const broken = lc1::Save::slot_directory(root, "Broken");
    std::filesystem::copy(fixtures / "saves/01", broken);
    std::ofstream{broken / "characters.yaml"} << "invalid";
    auto const slots = lc1::Save::slots(root);
    check(std::ranges::find(slots, "Broken") != slots.end(),
          "broken state files remain visible so loading can report their error");
    rejects_write([&] { lc1::Save invalid{broken}; }, "cannot read save file");
}

void save_round_trip()
{
    ScratchSave scratch{"save"};
    auto data = save_data();
    lc1::Save::write(scratch.directory(), data);
    auto const initial = lc1::Save{scratch.directory()};
    check(initial.characters().at(1).x == 1.0F && initial.characters().at(1).body_yaw == 35.0F &&
              initial.characters().at(1).look_pitch == -20.0F && initial.characters().at(2).patrol,
          "save restores poses and patrol state");
    check(initial.characters().at(100024).equipment ==
              lc1::Save{fixtures / "saves/01"}.characters().at(100024).equipment,
          "equipment enum maps survive serialization");

    // Move the player and transfer an ordinary member between two parties.
    auto &player_state = *std::ranges::find(data.characters, 1, &lc1::SerializedCharacter::keyid);
    player_state.x = 12.5F;
    // The next representable height above 2.7 is a real stair top. Rounding
    // down by even one ULP makes a valid pose intersect its supporting step.
    player_state.y = std::nextafter(2.7F, 3.F);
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
          "replacement save restores both sides of recruitment and UTF-8 names");
    check(saved.characters().at(1).y == player_state.y,
          "a character on a stair reloads at the exact supporting height");
    check(saved.characters().at(1).x == 12.5F && !saved.characters().at(2).patrol,
          "replacement save keeps movement and the stopped patrol");

    auto &recruit_state =
        *std::ranges::find(data.characters, 100025, &lc1::SerializedCharacter::keyid);
    recruit_state.companion_order = lc1::CompanionOrder::Follow;
    lc1::Save::write(scratch.directory(), data);
    check(lc1::Save{scratch.directory()}.characters().at(100025).companion_order ==
              lc1::CompanionOrder::Follow,
          "follow orders survive a save round trip");
    recruit_state.companion_order = lc1::CompanionOrder::Wait;
    lc1::Save::write(scratch.directory(), data);
    check(lc1::Save{scratch.directory()}.characters().at(100025).companion_order ==
              lc1::CompanionOrder::Wait,
          "wait orders survive a replacement save");

    // Abandoned staging is ignored; each committed record file remains directly editable.
    scratch.write("characters.yaml.tmp", "interrupted write");
    check(lc1::Save{scratch.directory()}.characters().at(1).x == 12.5F,
          "committed records win over unfinished staging");

    auto alternate = data;
    alternate.continent = {"prototype", 1};
    lc1::Save::write(scratch.directory(), alternate);
    check(lc1::Save{scratch.directory()}.continent() == alternate.continent,
          "save preserves the selected continent");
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
          "validation failure leaves the previous save readable");

    std::filesystem::remove(scratch.directory() / "characters.yaml.tmp");
    std::filesystem::create_directory(scratch.directory() / "characters.yaml.tmp");
    rejects_write([&] { lc1::Save::write(scratch.directory(), data); }, "cannot open save");
    check(lc1::Save{scratch.directory()}.characters().at(1).x == 12.5F,
          "staging open failure preserves the committed save");

    // A corrupt committed file is diagnosed, never silently replaced with a fresh world.
    scratch.write("characters.yaml", "broken: [");
    check_rejected_in(scratch, "cannot read save file");
}

void invalid_stowed_bow()
{
    ScratchSave scratch{"stowed-bow"};
    auto data = save_data();
    auto &actor = data.characters.front();
    actor.main_hand = 1001;
    actor.bag = {{1001, 1}};
    for (auto id : {1001U, 1004U, 99999U}) {
        actor.stowed_bow = id;
        rejects_write([&] { lc1::Save::write(scratch.directory(), data); }, "invalid stowed bow");
    }
}

void inventory_saves()
{
    ScratchSave scratch{"inventory"};
    auto data = save_data();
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
              "invalid inventory leaves the committed save unchanged");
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

void interrupted_save_installation()
{
    ScratchSave slot{"interrupted-slot"};
    ScratchSave next{"next-slot"};
    auto data = lc1::Save{slot.directory()}.data();
    data.session.players.front().character = 100025;
    std::ranges::find(data.characters, 100025U, &lc1::SerializedCharacter::keyid)->name =
        "New binding";
    lc1::Save::write(next.directory(), data);
    for (auto const &file : std::filesystem::directory_iterator(next.directory())) {
        auto destination = slot.directory() / file.path().filename();
        destination += ".tmp";
        std::filesystem::copy_file(file.path(), destination);
    }
    std::filesystem::create_directory(slot.directory() / ".save-ready");
    std::filesystem::rename(slot.directory() / "characters.yaml.tmp",
                            slot.directory() / "characters.yaml");
    lc1::Save const recovered{slot.directory()};
    auto const player = recovered.player(lc1::PlayerId{1});
    check(player == 100025 && recovered.characters().at(player).name == "New binding" &&
              !std::filesystem::exists(slot.directory() / ".save-ready") &&
              !std::filesystem::exists(slot.directory() / "session.yaml.tmp"),
          "reading completes an interrupted save before resolving cross-file references");
}

void character_levels()
{
    using namespace lc1;
    ScratchSave slot{"character-level"};
    for (int level : {0, -1, -9, -10, std::numeric_limits<int>::min()}) {
        auto const field = std::format("level: {}", level);
        slot.patch("characters.yaml", "level: 1", field);
        check_rejected_in(slot, std::format("invalid character level {}: minimum is 1", level));
        slot.patch("characters.yaml", field, "level: 1");
    }
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &player = world.player(PlayerId{1});
    check(player.level().value() == 1, "loading preserves the fixture character level");
    auto data = world.snapshot();
    Save::write(slot.directory(), data);
    rejects_write(
        [&] {
            data.characters.front().level = 0;
            Save::write(slot.directory(), data);
        },
        "invalid character level 0: minimum is 1");
    check(Save{slot.directory()}.characters().at(player.id().value).level.value() == 1,
          "an invalid level cannot replace the last good save");
}

void motion_profile_migration()
{
    using namespace lc1;
    ScratchSave slot{"motion-profile"};
    slot.patch("characters.yaml", "name: player",
               "name: player\n  model: {path: ./models/characters/runtime/knight.glb}");
    slot.patch("characters.yaml", "name: example",
               "name: example\n  model: {path: models/characters/runtime/bandit.glb, "
               "motion_profile: Standard}");
    slot.patch("characters.yaml", "name: Ed",
               "name: Ed\n  model: {path: models/characters/runtime/villager.glb}");
    Save const legacy{slot.directory()};
    check(legacy.characters().at(1).model.value().motion_profile.value() == MotionProfile::Knight &&
              legacy.characters().at(2).model.value().motion_profile.value() ==
                  MotionProfile::Bandit &&
              legacy.characters().at(100024).model.value().motion_profile.value() ==
                  MotionProfile::Villager,
          "legacy paths resolve once for both missing and previously serialized defaults");
    auto data = legacy.data();
    for (auto &actor : data.characters) {
        if (actor.keyid == 1)
            actor.model.value().path = "models/reskinned.glb";
        if (actor.keyid == 2)
            actor.model.value().motion_profile = MotionProfile::Clips;
    }
    Save::write(slot.directory(), data);
    GameWorld const world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const frame = capture_world(world);
    check(frame.character({1}).model->motion_profile.value() == MotionProfile::Knight &&
              frame.character({2}).model->motion_profile.value() == MotionProfile::Clips,
          "a reskin keeps its profile and an explicit clip-only binding wins over a legacy path");
}

void model_configuration_round_trip()
{
    ScratchSave scratch{"models"};
    auto data = save_data();
    for (auto &state : data.characters)
        state.patrol = false;
    auto const root = fixtures;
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
    data.characters.front().base_walk_speed = 2;
    data.characters.front().stride_scale = std::optional{.5F};
    data.characters.front().proportions.value().scale = .5F;
    data.characters.front().jump_height = 2;
    data.weapons.front().model = *weapon;
    for (auto &record : data.characters)
        record.main_hand = 0;
    data.characters.front().main_hand = data.weapons.front().keyid;
    lc1::Save::write(scratch.directory(), data);
    lc1::Save const restored{scratch.directory()};
    check(restored.characters().at(data.characters.front().keyid).model.value() == *character &&
              restored.weapons().at(data.weapons.front().keyid).model.value() == *weapon,
          "model hierarchy, animations and material survive save round trip");
    lc1::GameWorld const world{restored, dialog_catalog, fixtures};
    auto const snapshot = world.snapshot();
    auto const expected_walk = 2.F * std::pow(.5F * .5F, 2.F / 3.F);
    check(std::abs(world.characters().front()->walk_speed() - expected_walk) < 1e-6F &&
              snapshot.characters.front().stride_scale.value() == .5F &&
              snapshot.characters.front().base_walk_speed.value() == 2,
          "save and world capture retain the base stride and speed without baking in body scale");
    check(world.characters().front()->jump_height() == 2 &&
              snapshot.characters.front().jump_height.value() == 2,
          "configured jump height reaches runtime physics and survives snapshot capture");
    check(snapshot.characters.front().model.value() == *character &&
              snapshot.weapons.front().model.value() == *weapon,
          "runtime objects retain model configuration for saving without a device");
    check(world.characters().front()->melee().sequence() == 0,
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
          "invalid model configuration preserves the previous save");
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

void invalid_continents()
{
    check_rejected("unknown-continent", "continent.yaml", "id: missing\nversion: 1\n",
                   "unknown continent id");
    check_rejected("unknown-continent-version", "continent.yaml",
                   "id: present\nversion: 4294967295\n", "unsupported continent");
    check_rejected("retired-continent", "continent.yaml", "id: present\nversion: 2\n",
                   "unsupported continent");
    check_rejected("missing-continent-version", "continent.yaml", "id: present\n",
                   "cannot read save file");
}
} // namespace tests

int main(int argc, char **argv)
{
    if (argc == 2 && !std::string_view{argv[1]}.starts_with("--"))
        return tests::run_case("runtime_save_data", [&] {
            lc1::Save const save{argv[1]};
            tests::check(save.players().empty(),
                         "the default world must not reserve any characters");
            tests::check(save.characters().size() >= 2,
                         "the default world needs enough characters for two clients");
        });
    return tests::run(tests::cases, argc, argv);
}
