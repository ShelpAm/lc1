#include "lc1/game/session/save.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/utf8-path.hpp"

#include <rfl/yaml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <spdlog/spdlog.h>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lc1 {
namespace {

// A save file is a sequence of records. A missing or malformed file is fatal: a partial
// world would silently drop entities and leave references dangling.
template <typename Record>
std::vector<Record> read_save_file_sequence(std::filesystem::path const &directory,
                                            std::string_view name)
{
    auto const path = directory / name;
    auto stream = std::ifstream{path};
    if (!stream)
        fail("cannot open save file {}", path.string());
    auto records = rfl::yaml::read<std::vector<Record>, rfl::NoOptionals>(stream);
    if (!records)
        fail("cannot read save file {}: {}", path.string(), records.error().what());
    return *records;
}

template <typename Record>
Record read_save_file_single(std::filesystem::path const &directory, std::string_view name)
{
    auto const path = directory / name;
    auto stream = std::ifstream{path};
    if (!stream)
        fail("cannot open save file {}", path.string());
    auto records = rfl::yaml::read<Record, rfl::NoOptionals>(stream);
    if (!records)
        fail("cannot read save file {}: {}", path.string(), records.error().what());
    return *records;
}

// A duplicate keyid means two records claim the same identity; keeping either one
// silently would make every reference ambiguous.
template <typename Map> void insert_unique(Map &map, auto const &record, std::string_view kind)
{
    if (record.keyid == 0)
        fail("{} keyid must be nonzero", kind);
    if (!map.try_emplace(record.keyid, record).second)
        fail("duplicate {} keyid {}", kind, record.keyid);
}

template <typename Map> auto sorted_records(Map const &map)
{
    using Record = typename Map::mapped_type;
    std::vector<Record> records;
    records.reserve(map.size());
    for (auto const &[_, record] : map)
        records.push_back(record);
    std::ranges::sort(records, {}, &Record::keyid);
    return records;
}

bool valid_slot_name(std::string_view name)
{
    return !name.empty() && name.size() <= 128 && name.front() != ' ' && name.back() != ' ' &&
           name.back() != '.' && name.find_first_of("/\\:<>\"|?*") == std::string_view::npos &&
           std::ranges::none_of(name, [](unsigned char c) { return c < 32 || c == 127; });
}

std::string path_utf8(std::filesystem::path const &path)
{
    auto const utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

} // namespace

std::filesystem::path Save::slot_directory(std::filesystem::path const &root, std::string_view name)
{
    if (!valid_slot_name(name))
        fail("invalid save name: use 1-128 bytes without path separators or reserved characters");
    return root / path_from_utf8(name);
}

std::vector<std::string> Save::slots(std::filesystem::path const &root)
{
    std::vector<std::string> result;
    if (!std::filesystem::exists(root))
        return result;
    for (auto const &entry : std::filesystem::directory_iterator(root)) {
        if (!entry.is_directory())
            continue;
        auto const &path = entry.path();
        bool const seed = std::ranges::all_of(
            std::array{"factions", "equipments", "weapons", "parties", "characters", "session",
                       "continent"},
            [&](char const *name) {
                return std::filesystem::is_regular_file(path / (std::string{name} + ".yaml"));
            });
        if (seed) {
            auto const utf8 = path.filename().u8string();
            std::string name(utf8.begin(), utf8.end());
            // Exclude directories that cannot be selected through the naming interface.
            if (valid_slot_name(name))
                result.push_back(std::move(name));
        }
    }
    std::ranges::sort(result);
    return result;
}

Save::Save(std::filesystem::path directory) : directory_{std::move(directory)}, session_{}
{
    read_factions();
    read_equipments();
    read_weapons();
    read_parties();
    read_characters();
    read_session();
    continent_ = read_save_file_single<ContinentIdentity>(directory_, "continent.yaml");
    validate_references();
}

Save::Save(std::filesystem::path directory, SerializedWorld const &world)
    : directory_{std::move(directory)}, session_{}
{
    read_world(world);
    validate_references();
}

void Save::read_world(SerializedWorld const &world)
{
    session_ = world.session;
    std::ranges::sort(session_.players, {}, &SerializedPlayer::keyid);
    continent_ = world.continent;
    for (auto const &record : world.factions)
        insert_unique(factions_, record, "faction");
    for (auto const &record : world.equipments)
        insert_unique(equipments_, record, "equipment");
    for (auto const &record : world.weapons)
        insert_unique(weapons_, record, "weapon");
    for (auto const &record : world.parties)
        insert_unique(parties_, record, "party");
    for (auto record : world.characters) {
        std::ranges::sort(record.bag, {}, &SerializedResourceStack::keyid);
        insert_unique(characters_, record, "character");
    }
}

SerializedWorld Save::data() const
{
    return {.continent = continent_,
            .session = session_,
            .factions = sorted_records(factions_),
            .equipments = sorted_records(equipments_),
            .weapons = sorted_records(weapons_),
            .parties = sorted_records(parties_),
            .characters = sorted_records(characters_)};
}

void Save::write(std::filesystem::path const &directory, SerializedWorld const &world)
{
    Save const checked{directory, world};
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error)
        fail("cannot create save directory {}: {}", path_utf8(directory), error.message());
    auto const data = checked.data();
    auto stage = [&](std::string_view name, auto const &records) {
        auto const path = directory / std::format("{}.yaml.tmp", name);
        auto stream = std::ofstream{path, std::ios::binary | std::ios::trunc};
        if (!stream)
            fail("cannot open save staging file {}", path_utf8(path));
        rfl::yaml::write(records, stream);
        stream.close();
        if (!stream)
            fail("cannot write save staging file {}", path_utf8(path));
    };
    stage("factions", data.factions);
    stage("equipments", data.equipments);
    stage("weapons", data.weapons);
    stage("parties", data.parties);
    stage("characters", data.characters);
    stage("session", data.session);
    stage("continent", data.continent);
    // Stage every file before replacing any committed data.
    for (auto const name :
         {"factions", "equipments", "weapons", "parties", "characters", "session", "continent"}) {
        std::filesystem::rename(directory / std::format("{}.yaml.tmp", name),
                                directory / std::format("{}.yaml", name), error);
        if (error)
            fail("cannot commit save file {} in {}: {}", name, path_utf8(directory),
                 error.message());
    }
    spdlog::info("[save] saved to {}", path_utf8(directory));
}

SerializedCharacter serialize_character(Character const &character)
{
    auto const &config = character.config();
    auto const position = character.position();
    SerializedCharacter record{.keyid = config.keyid,
                               .name = config.name,
                               .sex = config.sex,
                               .age = config.age,
                               .party = config.party->keyid(),
                               .level = config.level,
                               .equipment = {},
                               .main_hand = config.main_hand ? config.main_hand->keyid() : 0,
                               .model = config.model,
                               .body = character.body(),
                               .proportions = character.proportions(),
                               .base_walk_speed = config.base_walk_speed,
                               .run_speed_bonus = config.run_speed_bonus,
                               .jump_height = character.jump_height(),
                               .x = position.x,
                               .y = position.y,
                               .z = position.z,
                               .body_yaw = character.body_yaw(),
                               .look_yaw = character.look_yaw(),
                               .look_pitch = character.look_pitch(),
                               .patrol = character.ai_controller() &&
                                         character.ai_controller()->patrolling(),
                               .companion_order = character.companion_order(),
                               .bag_capacity = character.bag().max_weight(),
                               .bag = {},
                               .health_lost = config.health_lost,
                               .flashlight_on = character.flashlight_on(),
                               .crouch_amount = character.crouch_amount()};
    for (auto const &[slot, equipment] : config.equipment)
        record.equipment.emplace(slot, equipment->keyid());
    for (auto const &[keyid, quantity] : character.bag().quantities())
        record.bag.push_back({keyid, quantity});
    std::ranges::sort(record.bag, {}, &SerializedResourceStack::keyid);
    return record;
}

SerializedParty serialize_party(Party const &party)
{
    SerializedParty record{.keyid = party.keyid(),
                           .faction = party.faction(),
                           .leader = party.leader() ? party.leader()->value : 0,
                           .members = {},
                           .captives = {}};
    for (auto member : party.members())
        record.members.push_back(member.value);
    for (auto captive : party.captives())
        record.captives.push_back(captive.value);
    return record;
}

void Save::read_factions()
{
    for (auto const &record :
         read_save_file_sequence<SerializedFaction>(directory_, "factions.yaml")) {
        insert_unique(factions_, record, "faction");
        spdlog::info("[save] {}: faction {} {} loaded", directory_.string(), record.keyid,
                     record.name);
    }
}

void Save::read_equipments()
{
    for (auto const &record :
         read_save_file_sequence<SerializedEquipment>(directory_, "equipments.yaml")) {
        insert_unique(equipments_, record, "equipment");
        spdlog::info("[save] {}: equipment {} {} loaded", directory_.string(), record.keyid,
                     to_string(record.type));
    }
}

void Save::read_weapons()
{
    for (auto const &record :
         read_save_file_sequence<SerializedWeapon>(directory_, "weapons.yaml")) {
        insert_unique(weapons_, record, "weapon");
        spdlog::info("[save] {}: weapon {} loaded", directory_.string(), record.keyid);
    }
}

void Save::read_parties()
{
    for (auto const &record :
         read_save_file_sequence<SerializedParty>(directory_, "parties.yaml")) {
        insert_unique(parties_, record, "party");
        spdlog::info("[save] {}: party {} of faction {} loaded", directory_.string(), record.keyid,
                     record.faction);
    }
}

void Save::read_characters()
{
    for (auto const &record :
         read_save_file_sequence<SerializedCharacter>(directory_, "characters.yaml")) {
        insert_unique(characters_, record, "character");
        spdlog::info("[save] {}: character {} {} loaded", directory_.string(), record.keyid,
                     record.name);
    }
}

void Save::read_session()
{
    session_ = read_save_file_single<SerializedSession>(directory_, "session.yaml");
    spdlog::info("[save] {}: {} player bindings, example {} loaded", directory_.string(),
                 session_.players.size(), session_.example);
}

void Save::validate_references() const
{
    for (auto const &[id, equipment] : equipments_) {
        if (!game::find_resource(id))
            fail("equipment {} refers to unknown resource", id);
        if (weapons_.contains(id))
            fail("resource {} has both equipment and weapon definitions", id);
        if (!std::isfinite(equipment.armor) || equipment.armor < 0)
            fail("equipment {} has invalid armor", id);
    }
    for (auto const &[_, weapon] : weapons_) {
        if (!game::find_resource(weapon.keyid))
            fail("weapon {} refers to unknown resource", weapon.keyid);
        if (!std::isfinite(weapon.attack) || weapon.attack < 0 || !std::isfinite(weapon.range) ||
            weapon.range <= 0)
            fail("weapon {} has invalid attack or range", weapon.keyid);
        validate_model_config(weapon.model.value());
    }
    for (auto const &[_, character] : characters_)
        validate_model_config(character.model.value());

    Continent::validate_identity(continent_);
    std::unordered_set<std::uint32_t> player_ids;
    std::unordered_set<std::uint32_t> controlled_characters;
    for (auto const &binding : session_.players) {
        if (binding.keyid == 0 || !player_ids.insert(binding.keyid).second)
            fail("player keyid must be nonzero and unique: {}", binding.keyid);
        character(binding.character, "player binding");
        if (!controlled_characters.insert(binding.character).second)
            fail("character {} has multiple players", binding.character);
    }
    if (session_.example != 0) {
        character(session_.example, "session example");
    }
    for (auto const &entry : parties_) {
        auto const &party = entry.second;
        if (!factions_.contains(party.faction))
            fail("party {} refers to unknown faction {}", party.keyid, party.faction);
        if (party.leader != 0)
            character(party.leader, std::format("party {} leader", party.keyid));
        for (auto const member : party.members)
            character(member, std::format("party {} member", party.keyid));
        for (auto const captive : party.captives)
            character(captive, std::format("party {} captive", party.keyid));
    }

    for (auto const &entry : characters_) {
        auto const &character_record = entry.second;
        if (!parties_.contains(character_record.party))
            fail("character {} refers to unknown party {}", character_record.keyid,
                 character_record.party);
        for (auto const &slot : character_record.equipment)
            if (!equipments_.contains(slot.second))
                fail("character {} refers to unknown equipment {}", character_record.keyid,
                     slot.second);
        if (character_record.main_hand && !weapons_.contains(character_record.main_hand))
            fail("character {} refers to unknown weapon {}", character_record.keyid,
                 character_record.main_hand);
    }
    // Keep referential diagnostics above independent of membership checks below.
    for (auto const &[_, party] : parties_) {
        auto check_owner = [&](std::uint32_t id) {
            if (characters_.at(id).party != party.keyid)
                fail("party {} lists character {} belonging to another party", party.keyid, id);
        };
        if (party.leader != 0)
            check_owner(party.leader);
        std::unordered_set<std::uint32_t> members;
        for (auto id : party.members) {
            check_owner(id);
            if (id == party.leader)
                fail("party {} leader {} must not appear in members", party.keyid, id);
            if (!members.insert(id).second)
                fail("party {} has duplicate member {}", party.keyid, id);
        }
        std::unordered_set<std::uint32_t> captives;
        for (auto id : party.captives) {
            check_owner(id);
            if (!captives.insert(id).second)
                fail("party {} has duplicate captive {}", party.keyid, id);
            if (id == party.leader || members.contains(id))
                fail("party {} character {} is both a companion and captive", party.keyid, id);
        }
    }
    for (auto const &[id, record] : characters_) {
        auto const &party = parties_.at(record.party);
        if (party.leader != id && !std::ranges::contains(party.members, id) &&
            !std::ranges::contains(party.captives, id))
            fail("character {} is not listed in its party {}", id, party.keyid);
        for (auto const &[slot, id] : record.equipment)
            if (equipments_.at(id).type != slot)
                fail("character {} equipment {} does not match its slot", record.keyid, id);
    }
    for (auto const &[id, state] : characters_) {
        auto const &config = state;
        float const max_health = 100.0F + static_cast<float>(config.level);
        if (!std::isfinite(state.health_lost.value()) || state.health_lost.value() < 0 ||
            state.health_lost.value() > max_health)
            fail("character {} has invalid saved health", id);
        game::Bag bag{state.bag_capacity};
        std::unordered_set<std::uint32_t> resources;
        for (auto const &stack : state.bag) {
            auto const *resource = game::find_resource(stack.keyid);
            if (!resource)
                fail("character {} bag refers to unknown resource {}", id, stack.keyid);
            if (stack.quantity == 0 || !resources.insert(stack.keyid).second)
                fail("character {} bag contains a zero quantity or duplicate resource {}", id,
                     stack.keyid);
            if (!bag.add(*resource, stack.quantity))
                fail("character {} bag exceeds its capacity", id);
        }
        if (!std::isfinite(state.x) || !std::isfinite(state.y) || !std::isfinite(state.z) ||
            !std::isfinite(state.body_yaw) || !std::isfinite(state.look_yaw) ||
            !std::isfinite(state.look_pitch) || std::abs(state.look_yaw) > 85.0F ||
            std::abs(state.look_pitch) > 89.0F)
            fail("character {} has invalid saved pose", id);
        if (state.patrol && controlled_characters.contains(id))
            fail("player character {} cannot patrol", id);
        if (state.companion_order != CompanionOrder::None &&
            state.companion_order != CompanionOrder::Follow &&
            state.companion_order != CompanionOrder::Wait)
            fail("character {} has an invalid companion order", id);
        if (state.companion_order != CompanionOrder::None) {
            auto const &party = parties_.at(characters_.at(id).party);
            if (controlled_characters.contains(id) || state.patrol || party.leader == 0 ||
                !std::ranges::contains(party.members, id))
                fail("character {} has an ineligible companion order", id);
        }
    }
}

SerializedCharacter const &Save::character(std::uint32_t keyid, std::string_view what) const
{
    auto const record = characters_.find(keyid);
    if (record == characters_.end())
        fail("{} refers to unknown character {}", what, keyid);
    return record->second;
}

} // namespace lc1

namespace lc1 {

std::filesystem::path const &Save::directory() const
{
    return directory_;
}

ContinentIdentity const &Save::continent() const
{
    return continent_;
}

std::uint32_t Save::player(PlayerId id) const
{
    auto const binding = std::ranges::find(session_.players, id.value, &SerializedPlayer::keyid);
    if (binding == session_.players.end())
        fail("unknown player {}", id.value);
    return binding->character;
}

std::vector<SerializedPlayer> const &Save::players() const
{
    return session_.players;
}

std::uint32_t Save::example() const
{
    return session_.example;
}

bool Save::has_example() const
{
    return session_.example != 0;
}

std::unordered_map<std::uint32_t, SerializedFaction> const &Save::factions() const
{
    return factions_;
}

std::unordered_map<std::uint32_t, SerializedEquipment> const &Save::equipments() const
{
    return equipments_;
}

std::unordered_map<std::uint32_t, SerializedWeapon> const &Save::weapons() const
{
    return weapons_;
}

std::unordered_map<std::uint32_t, SerializedParty> const &Save::parties() const
{
    return parties_;
}

std::unordered_map<std::uint32_t, SerializedCharacter> const &Save::characters() const
{
    return characters_;
}

} // namespace lc1
