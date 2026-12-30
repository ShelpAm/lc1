#include "lc1/game/session/save.hpp"

#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/utf8-path.hpp"

#include <rfl/yaml.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <spdlog/spdlog.h>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace lc1 {
namespace {

// reflect-cpp 0.25 uses std::to_string for YAML floats. Six decimal places
// can move a character below a supporting face. Keep the normal YAML schema
// and emit the shortest round-trippable representation for each float.
struct SaveWriter : rfl::yaml::Writer {
    using Writer::add_value_to_array;
    using Writer::add_value_to_object;
    using Writer::Writer;

    template <std::floating_point T>
    OutputVarType add_value_to_object(std::string_view const &key, T const &value,
                                      OutputObjectType *) const
    {
        return insert_value(key, std::format("{}", value));
    }

    template <std::floating_point T>
    OutputVarType add_value_to_array(T const &value, OutputArrayType *) const
    {
        return insert_value(std::format("{}", value));
    }
};

// A save file is a sequence of records. A missing or malformed file is fatal: a partial
// world would silently drop entities and leave references dangling.
template <typename Record>
std::vector<Record> read_save_file_sequence(std::filesystem::path const &directory,
                                            std::string_view name)
{
    auto const path = directory / name;
    auto stream = std::ifstream{path};
    if (!stream)
        throw Error("cannot open save file {}", path.string());
    auto records = rfl::yaml::read<std::vector<Record>, rfl::NoOptionals>(stream);
    if (!records)
        throw Error("cannot read save file {}: {}", path.string(), records.error().what());
    return *records;
}

template <typename Record>
Record read_save_file_single(std::filesystem::path const &directory, std::string_view name)
{
    auto const path = directory / name;
    auto stream = std::ifstream{path};
    if (!stream)
        throw Error("cannot open save file {}", path.string());
    auto records = rfl::yaml::read<Record, rfl::NoOptionals>(stream);
    if (!records)
        throw Error("cannot read save file {}: {}", path.string(), records.error().what());
    return *records;
}

// A duplicate keyid means two records claim the same identity; keeping either one
// silently would make every reference ambiguous.
template <typename Map> void insert_unique(Map &map, auto const &record, std::string_view kind)
{
    if (record.keyid == 0)
        throw Error("{} keyid must be nonzero", kind);
    if (!map.try_emplace(record.keyid, record).second)
        throw Error("duplicate {} keyid {}", kind, record.keyid);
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

// Little-endian fixed-width integers, independent of struct layout and host byte order.
void write_terrain(std::filesystem::path const &path, std::span<TerrainRecord const> records,
                   WaterState const &water)
{
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    if (!out)
        throw Error("cannot open terrain staging file {}", path_utf8(path));
    auto put = [&]<typename T>(T value) {
        auto bits = std::bit_cast<std::make_unsigned_t<T>>(value);
        for (std::size_t i = 0; i < sizeof(T); ++i)
            out.put(std::bit_cast<char>(static_cast<std::uint8_t>(bits >> (8 * i))));
    };
    out.write("LC1T", 4);
    put(std::uint32_t{8});
    put(static_cast<std::uint64_t>(records.size()));
    for (auto const &brick : records) {
        for (auto coordinate : {brick.x, brick.y, brick.z})
            put(static_cast<std::int32_t>(coordinate));
        put(static_cast<std::uint16_t>(brick.density.size()));
        for (std::size_t i = 0; i < brick.density.size(); ++i) {
            put(static_cast<std::int16_t>(brick.density[i]));
            put(static_cast<std::uint8_t>(brick.material[i]));
        }
    }
    put(water.step);
    put(water.elapsed_ns);
    put(std::bit_cast<std::uint64_t>(water.weather_seconds));
    put(std::bit_cast<std::uint64_t>(water.remainder));
    put(std::bit_cast<std::uint64_t>(water.vapor));
    put(static_cast<std::uint64_t>(water.runoff.size()));
    for (auto v : water.runoff)
        put(std::bit_cast<std::uint64_t>(v));
    // A legacy slot can be re-saved before GameWorld migrates its runoff.
    // Keep the original volume in runoff and emit a full set of empty reserves.
    for (std::size_t i = 0; i < water.runoff.size(); ++i) {
        auto const reserve = water.reserves.empty() ? BasinWater{} : water.reserves.at(i);
        put(std::bit_cast<std::uint64_t>(reserve.groundwater));
        put(std::bit_cast<std::uint64_t>(reserve.snow));
    }
    put(static_cast<std::uint64_t>(water.columns.size()));
    for (auto c : water.columns) {
        for (auto v : {c.x, c.y, c.z})
            put(static_cast<std::int32_t>(v));
        put(std::bit_cast<std::uint64_t>(c.depth));
        put(std::bit_cast<std::uint32_t>(c.discharge_x));
        put(std::bit_cast<std::uint32_t>(c.discharge_z));
    }
    put(static_cast<std::uint64_t>(water.regional_depths.size()));
    for (double depth : water.regional_depths)
        put(std::bit_cast<std::uint64_t>(depth));
    out.close();
    if (!out)
        throw Error("cannot write terrain staging file {}", path_utf8(path));
}

std::pair<std::vector<TerrainRecord>, WaterState> read_terrain(std::filesystem::path const &path)
{
    std::ifstream in{path, std::ios::binary};
    if (!in)
        throw Error("cannot open terrain file {}", path_utf8(path));
    auto get = [&]<typename T>(T) {
        std::make_unsigned_t<T> bits = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            auto const byte = in.get();
            if (byte == std::char_traits<char>::eof())
                throw Error("truncated terrain file {}", path_utf8(path));
            bits |= static_cast<std::make_unsigned_t<T>>(byte) << (8 * i);
        }
        return std::bit_cast<T>(bits);
    };
    std::array<char, 4> magic{};
    in.read(magic.data(), 4);
    auto const version = get(std::uint32_t{});
    if (std::string_view{magic.data(), 4} != "LC1T" || (version < 2 || version > 8))
        throw Error("unsupported terrain file {}", path_utf8(path));
    auto const count = get(std::uint64_t{});
    std::vector<TerrainRecord> records;
    for (std::uint64_t i = 0; i < count; ++i) {
        TerrainRecord brick{get(std::int32_t{}), get(std::int32_t{}), get(std::int32_t{}), {}, {}};
        auto const n = get(std::uint16_t{});
        constexpr auto side = Terrain::brick_cells;
        if (n != 1 && n != side * side * side)
            throw Error("invalid brick length {} in {}", n, path_utf8(path));
        brick.density.resize(n);
        brick.material.resize(n);
        for (std::size_t j = 0; j < n; ++j) {
            brick.density[j] = get(std::int16_t{});
            brick.material[j] = get(std::uint8_t{});
        }
        records.push_back(std::move(brick));
    }
    WaterState water;
    water.step = get(std::uint64_t{});
    water.elapsed_ns = version == 2 ? water.step * 250'000'000 : get(std::uint64_t{});
    water.weather_seconds =
        version >= 6 ? std::bit_cast<double>(get(std::uint64_t{})) : double(water.elapsed_ns) / 1e9;
    water.remainder = std::bit_cast<double>(get(std::uint64_t{}));
    if (version < 6)
        water.weather_seconds += water.remainder;
    water.vapor = std::bit_cast<double>(get(std::uint64_t{}));
    for (auto n = get(std::uint64_t{}); n > 0; --n)
        water.runoff.push_back(std::bit_cast<double>(get(std::uint64_t{})));
    if (version >= 5)
        for (std::size_t i = 0; i < water.runoff.size(); ++i)
            water.reserves.push_back({std::bit_cast<double>(get(std::uint64_t{})),
                                      std::bit_cast<double>(get(std::uint64_t{}))});
    for (auto n = get(std::uint64_t{}); n > 0; --n) {
        WaterColumn c{get(std::int32_t{}), get(std::int32_t{}), get(std::int32_t{}),
                      version >= 7 ? std::bit_cast<double>(get(std::uint64_t{}))
                                   : std::bit_cast<float>(get(std::uint32_t{}))};
        if (version >= 4) {
            c.discharge_x = std::bit_cast<float>(get(std::uint32_t{}));
            c.discharge_z = std::bit_cast<float>(get(std::uint32_t{}));
        }
        water.columns.push_back(c);
    }
    if (version >= 8)
        for (auto n = get(std::uint64_t{}); n > 0; --n)
            water.regional_depths.push_back(std::bit_cast<double>(get(std::uint64_t{})));
    if (in.peek() != std::char_traits<char>::eof() || in.bad())
        throw Error("invalid terrain file length {}", path_utf8(path));
    return {std::move(records), std::move(water)};
}

constexpr std::array save_files{"factions.yaml",  "equipments.yaml", "weapons.yaml",
                                "parties.yaml",   "characters.yaml", "session.yaml",
                                "continent.yaml", "terrain.bin"};
constexpr char ready_marker[] = ".save-ready";

void finish_save(std::filesystem::path const &directory)
{
    if (!std::filesystem::exists(directory / ready_marker))
        return;
    std::error_code error;
    for (auto const name : save_files) {
        auto const staged = directory / std::format("{}.tmp", name);
        if (!std::filesystem::exists(staged))
            continue;
        std::filesystem::rename(staged, directory / name, error);
        if (error)
            throw Error("cannot commit save file {} in {}: {}", name, path_utf8(directory),
                        error.message());
    }
    std::filesystem::remove(directory / ready_marker, error);
    if (error)
        throw Error("cannot finish save in {}: {}", path_utf8(directory), error.message());
}

} // namespace

std::filesystem::path Save::slot_directory(std::filesystem::path const &root, std::string_view name)
{
    if (!valid_slot_name(name))
        throw Error(
            "invalid save name: use 1-128 bytes without path separators or reserved characters");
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
        if (std::filesystem::is_directory(path / ready_marker) ||
            std::ranges::all_of(std::span{save_files}.first<7>(), [&](auto name) {
                return std::filesystem::is_regular_file(path / name);
            })) {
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

Save::Save(std::filesystem::path directory, std::optional<std::vector<SerializedPlayer>> players)
    : directory_{std::move(directory)}, session_{}
{
    auto const started = std::chrono::steady_clock::now();
    spdlog::info("[save] loading {}", path_utf8(directory_));
    finish_save(directory_);
    read_factions();
    read_equipments();
    read_weapons();
    read_parties();
    read_characters();
    read_session();
    if (players)
        session_.players = std::move(*players);
    continent_ = read_save_file_single<ContinentIdentity>(directory_, "continent.yaml");
    validate_references();
    spdlog::info("[save] loaded {} continent={} players={} characters={} parties={} factions={} "
                 "equipment={} weapons={} elapsed_ms={}",
                 path_utf8(directory_), continent_.id, session_.players.size(), characters_.size(),
                 parties_.size(), factions_.size(), equipments_.size(), weapons_.size(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count());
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

std::span<Tree const> Save::trees() const
{
    return session_.trees.value();
}

std::span<OreNode const> Save::ore_nodes() const
{
    return session_.ore_nodes.value();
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
    auto const started = std::chrono::steady_clock::now();
    spdlog::info("[save] writing {}", path_utf8(directory));
    Save const checked{directory, world};
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error)
        throw Error("cannot create save directory {}: {}", path_utf8(directory), error.message());
    finish_save(directory);
    for (auto const name : save_files) {
        auto const path = directory / name;
        if (std::filesystem::exists(path) && !std::filesystem::is_regular_file(path))
            throw Error("invalid save file {}", path_utf8(path));
    }
    auto const data = checked.data();
    auto stage = [&](std::string_view name, auto const &records) {
        auto const path = directory / std::format("{}.yaml.tmp", name);
        auto stream = std::ofstream{path, std::ios::binary | std::ios::trunc};
        if (!stream)
            throw Error("cannot open save staging file {}", path_utf8(path));
        using Records = std::remove_cvref_t<decltype(records)>;
        using Parser =
            rfl::parsing::Parser<rfl::yaml::Reader, SaveWriter, Records, rfl::Processors<>>;
        auto out = rfl::Ref<YAML::Emitter>::make();
        Parser::write(SaveWriter{out}, records, rfl::parsing::Parent<SaveWriter>::Root{});
        stream << out->c_str();
        stream.close();
        if (!stream)
            throw Error("cannot write save staging file {}", path_utf8(path));
    };
    stage("factions", data.factions);
    stage("equipments", data.equipments);
    stage("weapons", data.weapons);
    stage("parties", data.parties);
    stage("characters", data.characters);

    struct SessionMetadata {
        Relations relations;
        std::vector<SerializedPlayer> players;
        std::uint32_t example;
        Construction construction;
        std::vector<Tree> trees;
        std::vector<OreNode> ore_nodes;
        std::vector<DroppedItem> dropped_items;
        bool terrain_binary;
        std::vector<std::uint32_t> ruins;
        std::optional<Southfield> southfield;
        std::optional<Campaign> campaign;
        std::optional<double> world_hours;
    };

    auto const &session = data.session;
    stage("session", SessionMetadata{session.relations.value(), session.players, session.example,
                                     session.construction.value(), session.trees.value(),
                                     session.ore_nodes.value(), session.dropped_items.value(), true,
                                     session.ruins.value(), session.southfield, session.campaign,
                                     session.world_hours});
    write_terrain(directory / "terrain.bin.tmp", session.terrain.value(), session.water.value());
    stage("continent", data.continent);
    // Only a complete staged set can be published. A load or retry finishes interrupted renames.
    std::filesystem::create_directory(directory / ready_marker, error);
    if (error)
        throw Error("cannot publish save in {}: {}", path_utf8(directory), error.message());
    finish_save(directory);
    spdlog::info("[save] saved {} characters={} players={} elapsed_ms={}", path_utf8(directory),
                 data.characters.size(), data.session.players.size(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count());
}

void Save::read_factions()
{
    for (auto const &record :
         read_save_file_sequence<SerializedFaction>(directory_, "factions.yaml")) {
        insert_unique(factions_, record, "faction");
        spdlog::debug("[save] {}: faction {} {} loaded", path_utf8(directory_), record.keyid,
                      record.name);
    }
}

void Save::read_equipments()
{
    for (auto const &record :
         read_save_file_sequence<SerializedEquipment>(directory_, "equipments.yaml")) {
        insert_unique(equipments_, record, "equipment");
        spdlog::debug("[save] {}: equipment {} {} loaded", path_utf8(directory_), record.keyid,
                      to_string(record.type));
    }
}

void Save::read_weapons()
{
    for (auto const &record :
         read_save_file_sequence<SerializedWeapon>(directory_, "weapons.yaml")) {
        insert_unique(weapons_, record, "weapon");
        spdlog::debug("[save] {}: weapon {} loaded", path_utf8(directory_), record.keyid);
    }
}

void Save::read_parties()
{
    for (auto const &record :
         read_save_file_sequence<SerializedParty>(directory_, "parties.yaml")) {
        insert_unique(parties_, record, "party");
        spdlog::debug("[save] {}: party {} of faction {} loaded", path_utf8(directory_),
                      record.keyid, record.faction);
    }
}

void Save::read_characters()
{
    for (auto &record :
         read_save_file_sequence<SerializedCharacter>(directory_, "characters.yaml")) {
        // Old saves also serialized the default Standard explicitly. Migrate the three
        // former path bindings here so changing the asset later preserves its motion.
        auto &model = record.model.value();
        if (model.motion_profile.value() == MotionProfile::Standard &&
            !model.path.value().starts_with("builtin:")) {
            auto const path = path_from_utf8(model.path.value()).lexically_normal();
            if (path == "models/characters/runtime/knight.glb")
                model.motion_profile = MotionProfile::Knight;
            else if (path == "models/characters/runtime/bandit.glb")
                model.motion_profile = MotionProfile::Bandit;
            else if (path == "models/characters/runtime/villager.glb")
                model.motion_profile = MotionProfile::Villager;
        }
        insert_unique(characters_, record, "character");
        spdlog::debug("[save] {}: character {} {} loaded", path_utf8(directory_), record.keyid,
                      record.name);
    }
}

void Save::read_session()
{
    // Read legacy explicit bindings once; subsequent writes use character records only.
    struct SessionFile {
        rfl::DefaultVal<Relations> relations{};
        std::vector<SerializedPlayer> players;
        std::uint32_t example;
        rfl::DefaultVal<std::vector<AmbientPatrolBinding>> ambient_patrols{};
        rfl::DefaultVal<Construction> construction{};
        rfl::DefaultVal<std::vector<Tree>> trees{};
        rfl::DefaultVal<std::vector<OreNode>> ore_nodes{};
        rfl::DefaultVal<std::vector<DroppedItem>> dropped_items{};
        rfl::DefaultVal<std::vector<TerrainRecord>> terrain{};
        rfl::DefaultVal<bool> terrain_binary{false};
        rfl::DefaultVal<std::vector<std::uint32_t>> ruins{};
        rfl::DefaultVal<WaterState> water{};
        rfl::DefaultVal<std::optional<Southfield>> southfield{};
        rfl::DefaultVal<std::optional<Campaign>> campaign{};
        rfl::DefaultVal<std::optional<double>> world_hours{};
    };

    auto file = read_save_file_single<SessionFile>(directory_, "session.yaml");
    if (file.terrain_binary.value()) {
        if (!file.terrain.value().empty())
            throw Error("ambiguous terrain data in {}", path_utf8(directory_));
        auto [terrain, water] = read_terrain(directory_ / "terrain.bin");
        file.terrain = std::move(terrain);
        file.water = std::move(water);
    }
    session_.relations = std::move(file.relations);
    session_.players = std::move(file.players);
    session_.example = std::move(file.example);
    session_.construction = std::move(file.construction);
    session_.trees = std::move(file.trees);
    session_.ore_nodes = std::move(file.ore_nodes);
    session_.dropped_items = std::move(file.dropped_items);
    session_.terrain = std::move(file.terrain);
    session_.ruins = std::move(file.ruins);
    session_.water = std::move(file.water);
    session_.southfield = file.southfield.value();
    session_.campaign = std::move(file.campaign.value());
    session_.world_hours = file.world_hours.value();
    std::unordered_set<std::uint32_t> migrated;
    for (auto const &binding : file.ambient_patrols.value()) {
        auto found = characters_.find(binding.character);
        if (found == characters_.end())
            throw Error("ambient patrol refers to unknown character {}", binding.character);
        if (!migrated.insert(binding.character).second)
            throw Error("duplicate ambient patrol for character {}", binding.character);
        if (binding.route.empty())
            throw Error("character {} has an empty ambient patrol route", binding.character);
        auto &route = found->second.patrol_route.value();
        if (!route.empty() && route != binding.route)
            throw Error("character {} has conflicting patrol routes", binding.character);
        route = binding.route;
    }
    spdlog::debug("[save] {}: {} player bindings, example {} loaded", path_utf8(directory_),
                  session_.players.size(), session_.example);
}

void Save::validate_references()
{
    auto valid_hour = [](double hour) { return std::isfinite(hour) && hour >= 0; };
    if ((session_.world_hours && !valid_hour(*session_.world_hours)) ||
        (session_.campaign && !valid_hour(session_.campaign->hour)))
        throw Error("invalid world calendar");
    std::set<std::pair<std::uint32_t, std::uint32_t>> wars;
    for (auto const &[id, faction] : factions_)
        for (auto enemy : faction.wars.value()) {
            if (enemy == id || !factions_.contains(enemy) ||
                !wars.emplace(std::min(id, enemy), std::max(id, enemy)).second)
                throw Error("invalid or duplicate war between factions {} and {}", id, enemy);
        }
    if (auto const &state = session_.campaign) {
        auto role = [&](unsigned id) {
            if (id)
                character(id, "campaign");
        };
        for (auto &m : state->markets) {
            character(m.vendor, "market");
            role(m.owner);
            if (auto const &e = m.economy.value();
                e && (!e->land || !parties_.contains(e->residents)))
                throw Error("invalid local economy for vendor {}", m.vendor);
            std::unordered_set<unsigned> items;
            for (auto const &lot : m.materials.value()) {
                auto const *item = game::find_resource(lot.item);
                if (!item || item->category != game::ResourceCategory::Material ||
                    item == &game::grain || item == &game::wood || !items.insert(lot.item).second ||
                    !lot.quantity || !lot.sell || lot.sell > lot.buy)
                    throw Error("invalid material trade {} for vendor {}", lot.item, m.vendor);
            }
            if (!m.grain_base || !std::isfinite(m.hours) || m.hours < 0 || m.hours >= 12)
                throw Error("invalid harvest time");
        }
        for (auto &camp : state->camps) {
            if (!std::isfinite(camp.hours) || camp.hours < 0 || !parties_.contains(camp.party) ||
                !parties_.at(camp.party).raid_zone.value() ||
                (camp.ruler && !parties_.contains(camp.ruler)))
                throw Error("invalid campaign outpost {}", camp.party);
            role(camp.contractor);
        }
        for (auto const &quest : state->journal.value()) {
            character(quest.actor, "quest");
            bool const known =
                quest.kind == QuestKind::Bounty
                    ? std::ranges::contains(state->camps, quest.target, &Outpost::party)
                    : state->market(quest.target) != nullptr;
            if (!known || (quest.issuer && !state->market(quest.issuer)) || quest.notes.empty() ||
                std::ranges::any_of(quest.notes,
                                    [&](auto const &note) { return !valid_hour(note.hour); }))
                throw Error("invalid quest for character {} and target {}", quest.actor,
                            quest.target);
        }
        for (auto &r : state->reports) {
            character(r.witness, "witness");
            character(r.subject, "subject");
        }
        for (auto &w : state->wounded) {
            character(w.person, "casualty");
            role(w.captor);
        }
        std::set<unsigned> horse_ids, owners;
        for (auto &horse : state->horses) {
            role(horse.owner);
            auto const &brain = horse.ai.value();
            if (!(horse.hp() >= 0 && horse.hp() <= Horse::max_health) ||
                !std::isfinite(brain.flee_seconds) || !std::isfinite(brain.danger_x) ||
                !std::isfinite(brain.danger_z) || !std::isfinite(horse.reaction.value()) ||
                !std::isfinite(horse.speed.value()) || (horse.dead() && horse.rider))
                throw Error("invalid horse condition {}", horse.keyid);
            if (!horse.keyid || !horse_ids.insert(horse.keyid).second ||
                (horse.owner && !owners.insert(horse.owner).second) ||
                (horse.rider && horse.rider != horse.owner) || !std::isfinite(horse.x) ||
                !std::isfinite(horse.y) || !std::isfinite(horse.z) || !std::isfinite(horse.yaw))
                throw Error("invalid horse {}", horse.keyid);
        }
    }
    auto const &relations = session_.relations.value();
    for (auto r : relations.diplomacy)
        if (r.first == r.second || !factions_.contains(r.first) || !factions_.contains(r.second) ||
            r.opinion < -100 || r.opinion > 100 ||
            !wars.insert(std::minmax(r.first, r.second)).second)
            throw Error("invalid faction relation {} {}", r.first, r.second);
    std::set<std::pair<std::uint32_t, std::uint32_t>> grievances, crimes, raids;
    std::set<std::uint32_t> duelists, guards;
    for (auto g : relations.grudges)
        if (g.holder == g.target || !characters_.contains(g.holder) ||
            !characters_.contains(g.target) || !grievances.emplace(g.holder, g.target).second)
            throw Error("invalid grudge {} {}", g.holder, g.target);
    for (auto d : relations.duels)
        if (!characters_.contains(d.first) || !characters_.contains(d.second) ||
            !duelists.insert(d.first).second || !duelists.insert(d.second).second)
            throw Error("invalid duel {} {}", d.first, d.second);
    for (auto c : relations.crimes)
        if (!std::isfinite(c.sentence) || c.sentence < 0 || !characters_.contains(c.offender) ||
            !factions_.contains(c.faction) || !crimes.emplace(c.offender, c.faction).second)
            throw Error("invalid crime record {} {}", c.offender, c.faction);
    for (auto id : relations.guards)
        if (!characters_.contains(id) || !guards.insert(id).second)
            throw Error("invalid guard {}", id);
    for (auto r : relations.raids)
        if (!characters_.contains(r.raider) || !factions_.contains(r.faction) ||
            !raids.emplace(r.raider, r.faction).second)
            throw Error("invalid raid {} {}", r.raider, r.faction);
    for (auto const &[id, equipment] : equipments_) {
        if (!game::find_resource(id))
            throw Error("equipment {} refers to unknown resource", id);
        if (weapons_.contains(id))
            throw Error("resource {} has both equipment and weapon definitions", id);
        if (!std::isfinite(equipment.armor) || equipment.armor < 0)
            throw Error("equipment {} has invalid armor", id);
    }
    for (auto const &[_, weapon] : weapons_) {
        if (!game::find_resource(weapon.keyid))
            throw Error("weapon {} refers to unknown resource", weapon.keyid);
        if (!std::isfinite(weapon.attack) || weapon.attack < 0 || !std::isfinite(weapon.range) ||
            weapon.range <= 0)
            throw Error("weapon {} has invalid attack or range", weapon.keyid);
        validate_model_config(weapon.model.value());
    }
    for (auto const &[_, character] : characters_)
        validate_model_config(character.model.value());

    for (auto const &item : session_.dropped_items.value()) {
        if (auto const &hit = item.impact.value()) {
            if (hit->horse.value() && (hit->attached || !session_.campaign ||
                                       !std::ranges::contains(session_.campaign->horses,
                                                              hit->horse.value(), &Horse::keyid)))
                throw Error("invalid horse arrow target {}", hit->horse.value());
            auto finite = [](float v) { return std::isfinite(v); };
            float norm = std::hypot(hit->direction[0], hit->direction[1], hit->direction[2]);
            if (!game::ammunition(item.resource) || !finite(norm) || std::abs(norm - 1.F) > .01F ||
                !std::ranges::all_of(hit->offset, finite) || !finite(hit->yaw))
                throw Error("invalid arrow impact");
        }
        auto const fit = item.fit_half_width.value();
        if (!game::find_resource(item.resource) ||
            !std::ranges::all_of(item.position, [](float v) { return std::isfinite(v); }) ||
            (fit && (!std::isfinite(*fit) || *fit <= 0)))
            throw Error("invalid dropped item: {}", item.resource);
    }

    std::unordered_set<std::uint32_t> ore_ids;
    auto const &build = construction();
    if (!build.next_id)
        throw Error("invalid construction sequence");
    std::unordered_set<unsigned> sites, workers, posted;
    for (auto const &site : build.sites) {
        if (!site.id || site.id >= build.next_id || !sites.insert(site.id).second ||
            (site.town.value() ? site.party || site.kind < BuildKind::StoneWall ||
                                     !build.walls_initialized.value()
                               : !parties_.contains(site.party)) ||
            !std::isfinite(site.x) || !std::isfinite(site.y) || !std::isfinite(site.z) ||
            site.turns > 3 || !(site.length() > 0 && std::isfinite(site.length())) ||
            !site.cost.valid(site.kind) || site.delivered > site.cost.quantity() ||
            !(site.work >= 0 && site.work <= site.work_limit()) ||
            !(site.durability.value() >= 0 && site.durability.value() <= 100) ||
            !(site.repair_limit.value() >= 0 && site.repair_limit.value() <= 100) ||
            (site.complete() && !site.durability.value()) ||
            (!site.wall() && (site.durability.value() != 100 || site.repair_limit.value())) ||
            (!site.complete() && site.repair_limit.value()) ||
            (!site.contents.empty() && (!site.complete() || !site.storage())) ||
            (!site.guards.value().empty() && !site.post()) ||
            (site.open.value() && site.kind != BuildKind::Gate) ||
            (site.lit.value() && site.kind != BuildKind::Beacon && site.kind != BuildKind::Bell) ||
            site.contents.size() > BuildSite::chest_capacity ||
            std::ranges::any_of(site.contents, [&](unsigned id) {
                return !game::find_resource(id) || !site.can_store(id);
            }))
            throw Error("invalid construction site {}", site.id);
        for (auto id : site.guards.value()) {
            character(id, "guard");
            if (!posted.insert(id).second || (site.party && characters_.at(id).party != site.party))
                throw Error("invalid guard assignment {}", id);
        }
        for (auto id : site.helpers) {
            character(id, "construction worker");
            if (!workers.insert(id).second)
                throw Error("duplicate construction worker {}", id);
        }
    }
    std::set<std::pair<unsigned, unsigned>> defenses;
    for (auto const &state : build.defenses.value()) {
        if (!defenses.emplace(state.town, state.party).second ||
            (state.town ? state.party != 0 : !parties_.contains(state.party)) ||
            (state.suspect && !characters_.contains(state.suspect)) || !std::isfinite(state.x) ||
            !std::isfinite(state.z) || !(state.remaining >= 0 && std::isfinite(state.remaining)))
            throw Error("invalid defense state");
    }
    for (auto const &node : session_.ore_nodes.value()) {
        auto const &d = node.definition;
        auto const &i = node.instance;
        if (!node.keyid || !ore_ids.insert(node.keyid).second || !std::isfinite(d.radius) ||
            d.radius <= 0 || !std::isfinite(d.height) || d.height <= 0 ||
            !std::isfinite(d.respawn_seconds) || d.respawn_seconds <= 0 ||
            !std::ranges::all_of(i.position, [](float v) { return std::isfinite(v); }) ||
            i.remaining > 3 || i.produced > 3 || i.remaining + i.produced > 3 ||
            !std::isfinite(i.recovery) || i.recovery < 0 || i.recovery > d.respawn_seconds)
            throw Error("invalid ore node: {}", node.keyid);
        for (auto const &point : i.drop_positions.value())
            if (point && !std::ranges::all_of(*point, [](float v) { return std::isfinite(v); }))
                throw Error("invalid ore drop position: {}", node.keyid);
        for (unsigned j = i.produced; j < 3; ++j)
            if (i.drops[j])
                throw Error("ore drop has not been produced: {}", node.keyid);
    }
    std::unordered_set<std::uint32_t> tree_ids;
    for (auto const &tree : session_.trees.value()) {
        auto const &state = tree.instance;
        if (tree.keyid == 0 || !tree_ids.insert(tree.keyid).second ||
            !std::isfinite(tree.definition.trunk_radius) || tree.definition.trunk_radius <= 0 ||
            !std::isfinite(tree.definition.scale.value()) || tree.definition.scale.value() <= 0 ||
            !std::isfinite(tree.definition.yaw.value()) ||
            !std::ranges::all_of(state.ground_offsets.value(),
                                 [](float x) { return std::isfinite(x); }) ||
            tree.definition.cuts_required == 0 || state.cuts > tree.definition.cuts_required ||
            !std::isfinite(state.fall_time) || state.fall_time < 0 ||
            state.fall_time > Tree::fall_duration ||
            (state.cuts < tree.definition.cuts_required && state.fall_time != 0) ||
            !std::ranges::all_of(state.position, [](float x) { return std::isfinite(x); }) ||
            !std::ranges::all_of(state.log_offset, [](float x) { return std::isfinite(x); }) ||
            (!tree.fallen() &&
             (state.log_offset != std::array<float, 3>{} || state.pruned.value())) ||
            std::ranges::any_of(state.section_cuts.value(), [](unsigned n) { return n > 2; }) ||
            (!state.pruned.value() && state.section_cuts.value() != std::array<unsigned, 2>{}) ||
            (!state.pruned.value() &&
             std::ranges::any_of(state.detached.value(), [](bool b) { return b; })))
            throw Error("invalid tree definition or state: {}", tree.keyid);
        for (unsigned i = 0; i < 3; ++i)
            if (state.collected.value()[i] && !tree.section_detached(i))
                throw Error("collected tree section has not been cut: {}", tree.keyid);
    }
    if (auto const &v = session_.southfield) {
        std::set staff{v->merchant, v->host, v->traveller, v->farmer};
        if (continent_.id != "present" || staff.size() != 4 || !std::isfinite(v->hour) ||
            v->hour < 0 || !std::isfinite(v->checkout) ||
            (v->guest ? v->checkout <= v->hour : v->checkout != 0))
            throw Error("invalid Southfield service roles or calendar");
        for (auto id : staff)
            character(id, "Southfield resident");
        if (v->guest)
            character(v->guest, "Southfield guest");
        if (v->courier.value())
            character(v->courier.value(), "Southfield courier");
        for (auto const &q : v->quotes.value()) {
            character(q.person, "market report");
            if (!std::isfinite(q.hour) || q.hour < 0)
                throw Error("invalid market report time");
        }
        for (auto const &r : v->robberies.value()) {
            if (r.finisher.value())
                character(r.finisher.value(), "bounty victor");
            for (auto const &a : r.accounts.value()) {
                character(a.person, "robbery witness");
                if (a.source)
                    character(a.source, "robbery source");
                if (!a.stolen || a.stolen > r.stolen)
                    throw Error("invalid robbery account");
            }
            character(r.trader, "robbed merchant");
            character(r.raider, "caravan raider");
            if (!parties_.contains(r.gang) || !r.stolen || !std::isfinite(r.hour) ||
                !std::isfinite(r.arrival) || r.hour < 0 ||
                (r.heard_by(v->host) && r.arrival < r.hour) || !std::isfinite(r.x) ||
                !std::isfinite(r.z) || (r.victor && !parties_.contains(r.victor)) ||
                (r.paid && !r.victor))
                throw Error("invalid robbery of merchant {}", r.trader);
        }
    }
    Continent::validate_identity(continent_);
    terrain_ = Terrain{session_.terrain.value()};
    std::ranges::sort(session_.players, {}, &SerializedPlayer::keyid);
    std::unordered_set<std::uint32_t> player_ids;
    std::unordered_set<std::uint32_t> controlled_characters;
    for (auto const &binding : session_.players) {
        if (binding.keyid == 0 || !player_ids.insert(binding.keyid).second)
            throw Error("player keyid must be nonzero and unique: {}", binding.keyid);
        character(binding.character, "player binding");
        if (!controlled_characters.insert(binding.character).second)
            throw Error("character {} has multiple players", binding.character);
    }
    if (session_.example != 0) {
        character(session_.example, "session example");
    }
    for (auto const &entry : parties_) {
        auto const &party = entry.second;
        if (!factions_.contains(party.faction))
            throw Error("party {} refers to unknown faction {}", party.keyid, party.faction);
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
            throw Error("character {} refers to unknown party {}", character_record.keyid,
                        character_record.party);
        for (auto const &slot : character_record.equipment)
            if (!equipments_.contains(slot.second))
                throw Error("character {} refers to unknown equipment {}", character_record.keyid,
                            slot.second);
        if (character_record.main_hand && !weapons_.contains(character_record.main_hand))
            throw Error("character {} refers to unknown weapon {}", character_record.keyid,
                        character_record.main_hand);
    }
    // Index the validated roster once. Scanning each party for every actor
    // is quadratic for a continent with one large civilian party.
    std::unordered_set<std::uint32_t> companions, prisoners;
    for (auto const &[_, party] : parties_) {
        auto check_owner = [&](std::uint32_t id) {
            if (characters_.at(id).party != party.keyid)
                throw Error("party {} lists character {} belonging to another party", party.keyid,
                            id);
        };
        if (party.leader != 0)
            check_owner(party.leader);
        std::unordered_set<std::uint32_t> members;
        for (auto id : party.members) {
            check_owner(id);
            if (id == party.leader)
                throw Error("party {} leader {} must not appear in members", party.keyid, id);
            if (!members.insert(id).second)
                throw Error("party {} has duplicate member {}", party.keyid, id);
        }
        if (auto const &zone = party.raid_zone.value();
            zone && (!std::isfinite(zone->x) || !std::isfinite(zone->z) ||
                     !std::isfinite(zone->radius) || zone->radius <= 0))
            throw Error("invalid raid zone in party {}", party.keyid);
        std::unordered_set<unsigned> groups, assigned;
        for (auto const &group : party.formations.value()) {
            if (!party.leader || !group.number || group.number > 9 ||
                !groups.insert(group.number).second || group.members.empty() ||
                !std::isfinite(group.x) || !std::isfinite(group.z) || !std::isfinite(group.yaw) ||
                (group.depth.value() && (group.columns || group.shape == FormationShape::Column)) ||
                group.wedge_angle.value() < 60 || group.wedge_angle.value() > 120 ||
                group.wedge_angle.value() % 15 != 0 ||
                !(group.spacing >= .8F && group.spacing <= 4.F) ||
                !(group.morale >= 0 && group.morale <= 1) ||
                !(group.training >= 0 && group.training <= 1) ||
                (group.commander && !std::ranges::contains(group.members, group.commander)))
                throw Error("invalid formation {} in party {}", group.number, party.keyid);
            for (auto id : group.members)
                if (!members.contains(id) || controlled_characters.contains(id) ||
                    !assigned.insert(id).second ||
                    characters_.at(id).companion_order != CompanionOrder::Follow)
                    throw Error("invalid formation member {} in party {}", id, party.keyid);
        }
        std::unordered_set<std::uint32_t> contracted;
        for (auto const &c : party.contracts.value()) {
            if (!members.contains(c.member) || !contracted.insert(c.member).second ||
                !parties_.contains(c.home_party) || c.home_party == party.keyid ||
                c.type == ServiceType::Companion ||
                !(c.hours_remaining > 0 && c.hours_remaining <= 168) || c.missed_weeks >= 3)
                throw Error("invalid service contract in party {} for character {}", party.keyid,
                            c.member);
        }
        companions.insert(members.begin(), members.end());
        for (auto id : party.captives) {
            check_owner(id);
            if (!prisoners.insert(id).second)
                throw Error("party {} has duplicate captive {}", party.keyid, id);
            if (id == party.leader || members.contains(id))
                throw Error("party {} character {} is both a companion and captive", party.keyid,
                            id);
        }
    }
    for (auto const &[id, record] : characters_) {
        auto const &party = parties_.at(record.party);
        if (party.leader != id && !companions.contains(id) && !prisoners.contains(id))
            throw Error("character {} is not listed in its party {}", id, party.keyid);
        for (auto const &[slot, id] : record.equipment)
            if (equipments_.at(id).type != slot)
                throw Error("character {} equipment {} does not match its slot", record.keyid, id);
    }
    for (auto const &[id, state] : characters_) {
        if (state.archery.value() > 100)
            throw Error("character {} has invalid archery skill", id);
        if (!(state.courage.value() >= 0 && state.courage.value() <= 1 &&
              state.morale.value() >= 0 && state.morale.value() <= 1))
            throw Error("character {} has invalid courage or morale", id);
        if (!state.level.allows_health_loss(state.health_lost.value()))
            throw Error("character {} has invalid saved health", id);
        game::Bag bag{state.bag_capacity};
        std::unordered_set<std::uint32_t> resources;
        for (auto const &stack : state.bag) {
            auto const *resource = game::find_resource(stack.keyid);
            if (!resource)
                throw Error("character {} bag refers to unknown resource {}", id, stack.keyid);
            if (stack.quantity == 0 || !resources.insert(stack.keyid).second)
                throw Error("character {} bag contains a zero quantity or duplicate resource {}",
                            id, stack.keyid);
            if (!bag.add(*resource, stack.quantity))
                throw Error("character {} bag exceeds its capacity", id);
        }
        if (!std::isfinite(state.x) || !std::isfinite(state.y) || !std::isfinite(state.z) ||
            !std::isfinite(state.body_yaw) || !std::isfinite(state.look_yaw) ||
            !std::isfinite(state.look_pitch) || std::abs(state.look_yaw) > 85.0F ||
            std::abs(state.look_pitch) > 89.0F)
            throw Error("character {} has invalid saved pose", id);
        if (auto const bow = state.stowed_bow.value();
            bow && (!state.main_hand ||
                    weapons_.at(state.main_hand).action.value() != WeaponAction::MeleeAttack ||
                    !weapons_.contains(bow) ||
                    weapons_.at(bow).action.value() != WeaponAction::RangedAttack ||
                    !bag.quantity_of(bow)))
            throw Error("character {} has an invalid stowed bow {}", state.keyid, bow);
        if (!std::isfinite(state.attack_recovery.value()) || state.attack_recovery.value() < 0)
            throw Error("character {} has invalid attack recovery", id);
        auto const &fall = state.fall.value();
        if (!(fall.remaining >= 0 && fall.remaining <= Fall::duration) || !std::isfinite(fall.vx) ||
            !std::isfinite(fall.vz))
            throw Error("invalid fall for character {}", id);
        if (!std::isfinite(state.hit_reaction.value()) || state.hit_reaction.value() < 0)
            throw Error("character {} has invalid hit reaction", id);
        if (auto const &strike = state.thrust.value(); strike) {
            if (!(strike->elapsed >= 0 && strike->elapsed < combat::swing_duration) ||
                (!strike->unarmed &&
                 (!state.main_hand ||
                  weapons_.at(state.main_hand).action.value() != WeaponAction::MeleeAttack)) ||
                std::ranges::any_of(strike->victims, [&](auto victim) {
                    return id == victim || !characters_.contains(victim);
                }))
                throw Error("character {} has invalid thrust progress", id);
        }
        auto const &journey = state.journey.value();
        if (journey) {
            if (!state.patrol || id == session_.example ||
                journey->stops.empty() == state.patrol_route.value().empty() ||
                !(std::isfinite(journey->arrival_radius) && journey->arrival_radius > 0))
                throw Error("character {} has invalid journey", id);
            for (auto const &stop : journey->stops)
                if (!std::isfinite(stop.x) || !std::isfinite(stop.y) || !std::isfinite(stop.z) ||
                    !std::isfinite(stop.wait_seconds) || stop.wait_seconds < 0 ||
                    (stop.market && (journey->stops.size() < 2 ||
                                     !characters_.contains(stop.market) || stop.market == id)))
                    throw Error("character {} has invalid route stop", id);
            if (auto const &caravan = journey->caravan.value()) {
                if (!caravan->max_lots || journey->stops.empty() || !journey->stops.front().market)
                    throw Error("caravan {} needs a source and a positive load limit", id);
                auto const trade_good = [](unsigned key) {
                    auto const *item = game::find_resource(key);
                    return item && item->category != game::ResourceCategory::Currency;
                };
                std::set<std::pair<unsigned, unsigned>> quotes;
                for (auto const &bid : caravan->bids)
                    if (!trade_good(bid.item) || !bid.quantity ||
                        !characters_.contains(bid.buyer) || bid.buyer == id ||
                        (bid.observed.value() && !valid_hour(bid.observed.value()->hour)) ||
                        !quotes.emplace(bid.buyer, bid.item).second)
                        throw Error("invalid caravan bid for character {}", id);
                auto space = caravan->max_lots;
                for (auto const *load : {&caravan->cargo.value(), &caravan->backhaul.value()}) {
                    if (!*load)
                        continue;
                    auto const &cargo = **load;
                    if (!trade_good(cargo.item) || !cargo.quantity || !cargo.cost || !cargo.lots ||
                        cargo.lots > space)
                        throw Error("invalid shipment for character {}", id);
                    space -= cargo.lots;
                }
            }
        }
        if (state.patrol && id != session_.example && state.patrol_route.value().empty() &&
            !journey)
            throw Error("character {} has no assigned patrol route", id);
        if (state.patrol && controlled_characters.contains(id))
            throw Error("player character {} cannot patrol", id);
        if (state.companion_order != CompanionOrder::None &&
            state.companion_order != CompanionOrder::Follow &&
            state.companion_order != CompanionOrder::Wait)
            throw Error("character {} has an invalid companion order", id);
        if (state.companion_order != CompanionOrder::None) {
            auto const &party = parties_.at(characters_.at(id).party);
            if (controlled_characters.contains(id) || state.patrol || party.leader == 0 ||
                !companions.contains(id))
                throw Error("character {} has an ineligible companion order", id);
        }
    }
}

SerializedCharacter const &Save::character(std::uint32_t keyid, std::string_view what) const
{
    auto const record = characters_.find(keyid);
    if (record == characters_.end())
        throw Error("{} refers to unknown character {}", what, keyid);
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
        throw Error("unknown player {}", id.value);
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

std::vector<AmbientPatrolBinding> Save::ambient_patrols() const
{
    std::vector<AmbientPatrolBinding> bindings;
    for (auto const &[id, character] : characters_)
        if (!character.patrol_route.value().empty())
            bindings.push_back({id, character.patrol_route.value()});
    std::ranges::sort(bindings, {}, &AmbientPatrolBinding::character);
    return bindings;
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
