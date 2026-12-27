#pragma once
#include "lc1/error.hpp"
#include "lc1/game/party/formation.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/world/campaign.hpp"
#include "lc1/game/world/construction.hpp"

#include "lc1/game/world/relations.hpp"
#include "lc1/game/world/southfield.hpp"

#include "lc1/game/party/service.hpp"

#include "lc1/game/terrain/hydrology.hpp"

#include "lc1/game/world/dropped-item.hpp"
#include "lc1/game/world/ore-node.hpp"
#include "lc1/game/world/tree.hpp"

#include "lc1/game/character/animation-motion.hpp"
#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-level.hpp"
#include "lc1/game/character/character-proportions.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/character/equipment.hpp"
#include "lc1/game/character/gender.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/continent/identity.hpp"
#include "lc1/game/party/companion-order.hpp"
#include "lc1/game/player/player-id.hpp"
#include "lc1/game/resources/resource.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rfl {
template <typename T> struct Reflector;

template <> struct Reflector<lc1::Gender> {
    using ReflType = std::string;

    static lc1::Gender to(std::string const &value)
    {
        if (value == "male")
            return lc1::Gender::Male;
        if (value == "female")
            return lc1::Gender::Female;
        throw lc1::Error("Invalid gender '{}', expected male or female", value);
    }

    static std::string from(lc1::Gender value)
    {
        return value == lc1::Gender::Male ? "male" : "female";
    }
};

template <> struct Reflector<lc1::CharacterLevel> {
    using ReflType = int;

    static lc1::CharacterLevel to(int value) { return value; }

    static int from(lc1::CharacterLevel level) { return level.value(); }
};
} // namespace rfl

namespace lc1 {

// Saves store one record kind per file, for both authored worlds and saved progress.
// Offline scenarios may include player bindings. Records hold keyids where runtime
// objects holds a borrowed pointer, so a file never depends on address or on load order. See
// docs/technical-design/save-data.md.
struct SerializedFaction {
    std::uint32_t keyid;
    std::string name;
    rfl::DefaultVal<std::vector<std::uint32_t>> wars{};
};

struct SerializedEquipment {
    std::uint32_t keyid; // Same identity as ResourceDefinition, not an instance id.
    EquipmentType type;
    float armor;
};

struct SerializedWeapon {
    std::uint32_t keyid; // Same identity as ResourceDefinition, not an instance id.
    float attack;
    float range;
    rfl::DefaultVal<float> attack_duration{combat::swing_duration};
    rfl::DefaultVal<ModelConfig> model;
    rfl::DefaultVal<WeaponAction> action{WeaponAction::MeleeAttack};
};

struct SerializedParty {
    std::uint32_t keyid;
    std::uint32_t faction;
    std::uint32_t leader;               // 0 means the party has no leader yet.
    std::vector<std::uint32_t> members; // Ordinary members only; excludes the leader.
    std::vector<std::uint32_t> captives;
    rfl::DefaultVal<std::vector<ServiceContract>> contracts{};
    rfl::DefaultVal<std::vector<Formation>> formations{};
    rfl::DefaultVal<std::optional<RaidZone>> raid_zone{};
};

struct SerializedPlayer {
    std::uint32_t keyid;
    std::uint32_t character;
};

struct AmbientPatrolBinding {
    std::uint32_t character;
    std::string route;
};

// Persistent bindings, independent of which local client is viewing the world.
// Servers start without bindings. Only offline scenarios can specify a roster.
struct SerializedSession {
    rfl::DefaultVal<Relations> relations{};
    std::vector<SerializedPlayer> players;
    std::uint32_t example; // 0 means this save has no AI demonstration.
    rfl::DefaultVal<Construction> construction{};
    rfl::DefaultVal<std::vector<Tree>> trees{};
    rfl::DefaultVal<std::vector<OreNode>> ore_nodes{};
    rfl::DefaultVal<std::vector<DroppedItem>> dropped_items{};
    rfl::DefaultVal<std::vector<TerrainRecord>> terrain{};
    rfl::DefaultVal<std::vector<std::uint32_t>> ruins{};
    rfl::DefaultVal<WaterState> water{};
    std::optional<Southfield> southfield{};
    std::optional<Campaign> campaign{};
    std::optional<double> world_hours{};
};

using SerializedResourceStack = game::ResourceStack;

struct RouteStop {
    float x, y, z;
    float wait_seconds;
    bool sprint;
    std::uint32_t market;
    bool sell_grain;
};

struct Journey {
    std::uint32_t target;
    float wait_remaining;
    float arrival_radius;
    std::vector<RouteStop> stops; // Empty when patrol_route names the authored path.
    rfl::DefaultVal<std::optional<Caravan>> caravan{};
};

struct SerializedCharacter {
    std::uint32_t keyid;
    std::string name;
    Gender gender;
    int age;
    std::uint32_t party;
    CharacterLevel level;
    rfl::DefaultVal<unsigned> archery{0};
    rfl::DefaultVal<Recruitment> recruitment{};
    rfl::DefaultVal<std::uint32_t> renown{0};
    rfl::DefaultVal<CombatBehavior> combat_behavior{CombatBehavior::Defensive};
    rfl::DefaultVal<float> courage{.5F};
    rfl::DefaultVal<float> morale{1.F};
    rfl::DefaultVal<bool> routing{false};
    // An enum cannot be a YAML mapping key, so reflect-cpp writes each map as a sequence
    // of [key, value] pairs: "- [Head, 10]".
    std::map<EquipmentType, std::uint32_t> equipment;
    std::uint32_t main_hand = 0; // 0 means empty.
    rfl::DefaultVal<std::uint32_t> stowed_bow{0};
    rfl::DefaultVal<ModelConfig> model;
    rfl::DefaultVal<std::string> movement_profile{""};
    rfl::DefaultVal<ControlStyle> control_style{ControlStyle::Combat};
    rfl::DefaultVal<CharacterBody> body;
    rfl::DefaultVal<CharacterProportions> proportions;
    rfl::DefaultVal<float> base_walk_speed{1.4F};
    rfl::DefaultVal<float> run_speed_bonus{1.4F};
    rfl::DefaultVal<std::optional<float>> stride_scale{};
    rfl::DefaultVal<float> jump_height{0.5F};
    float x;
    float y;
    float z;
    float body_yaw;
    float look_yaw;
    float look_pitch;
    bool patrol;
    rfl::DefaultVal<std::string> patrol_route{""};
    rfl::DefaultVal<std::optional<Journey>> journey{};
    rfl::DefaultVal<float> attack_recovery{0};
    rfl::DefaultVal<std::optional<MeleeProgress>> thrust{};
    rfl::DefaultVal<float> hit_reaction{0};
    rfl::DefaultVal<Fall> fall{};
    CompanionOrder companion_order = CompanionOrder::None;
    std::uint32_t bag_capacity = game::default_bag_capacity; // Grams.
    std::vector<SerializedResourceStack> bag = {};
    rfl::DefaultVal<float> health_lost{0.0F};
    rfl::DefaultVal<bool> flashlight_on{false};
    rfl::DefaultVal<float> crouch_amount{0};
};

// Complete in-memory world data, validated before writing its separate record files.
struct SerializedWorld {
    ContinentIdentity continent{"present", present_continent_version};
    SerializedSession session;
    std::vector<SerializedFaction> factions;
    std::vector<SerializedEquipment> equipments;
    std::vector<SerializedWeapon> weapons;
    std::vector<SerializedParty> parties;
    std::vector<SerializedCharacter> characters;
};

// The saved world as data: one directory of YAML files, decoded once and checked for
// duplicate ids and dangling references. The session file names player bindings, so no character
// keyid is special to the game code. Save owns no runtime object, so it can be loaded
// without a device, a continent or a window, and the world that GameWorld builds from it
// borrows nothing back.
class Save {
  public:
    // Server connections and offline scenarios can supply their own player roster.
    explicit Save(std::filesystem::path directory,
                  std::optional<std::vector<SerializedPlayer>> players = std::nullopt);

    // Names identify one child directory under the save collection.
    static std::filesystem::path slot_directory(std::filesystem::path const &root,
                                                std::string_view name);
    static std::vector<std::string> slots(std::filesystem::path const &root);

    // Validate and stage all record files before replacing the saved files.
    static void write(std::filesystem::path const &directory, SerializedWorld const &world);
    SerializedWorld data() const;

    Construction const &construction() const { return session_.construction.value(); }

    std::span<Tree const> trees() const;
    std::span<OreNode const> ore_nodes() const;

    std::span<DroppedItem const> dropped_items() const { return session_.dropped_items.value(); }

    std::filesystem::path const &directory() const;

    auto world_hours() const { return session_.world_hours; }

    auto const &campaign() const { return session_.campaign; }

    auto const &southfield() const { return session_.southfield; }

    Relations const &relations() const { return session_.relations.value(); }

    auto const &water() const { return session_.water.value(); }

    auto const &ruins() const { return session_.ruins.value(); }

    Terrain const &terrain() const { return terrain_; }

    ContinentIdentity const &continent() const;

    std::uint32_t player(PlayerId id) const;

    std::vector<SerializedPlayer> const &players() const;

    // 0 when the save has no AI demonstration; never a valid character keyid.
    std::uint32_t example() const;

    bool has_example() const;
    std::vector<AmbientPatrolBinding> ambient_patrols() const;

    std::unordered_map<std::uint32_t, SerializedFaction> const &factions() const;

    std::unordered_map<std::uint32_t, SerializedEquipment> const &equipments() const;

    std::unordered_map<std::uint32_t, SerializedWeapon> const &weapons() const;

    std::unordered_map<std::uint32_t, SerializedParty> const &parties() const;

    std::unordered_map<std::uint32_t, SerializedCharacter> const &characters() const;

  private:
    Save(std::filesystem::path directory, SerializedWorld const &world);
    void read_world(SerializedWorld const &world);
    void read_factions();
    void read_equipments();
    void read_weapons();
    void read_parties();
    void read_characters();
    void read_session();
    // Every keyid a record names must exist, checked before any runtime object is built:
    // a dangling reference is a data error, not a half-built world.
    void validate_references();
    // Shared by the session record and the world records, so a dangling keyid always
    // reports the same way no matter which file named it.
    SerializedCharacter const &character(std::uint32_t keyid, std::string_view what) const;

    std::filesystem::path directory_;
    SerializedSession session_;
    Terrain terrain_;
    ContinentIdentity continent_{};
    std::unordered_map<std::uint32_t, SerializedFaction> factions_;
    std::unordered_map<std::uint32_t, SerializedEquipment> equipments_;
    std::unordered_map<std::uint32_t, SerializedWeapon> weapons_;
    std::unordered_map<std::uint32_t, SerializedParty> parties_;
    std::unordered_map<std::uint32_t, SerializedCharacter> characters_;
};

} // namespace lc1
