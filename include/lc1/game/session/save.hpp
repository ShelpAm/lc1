#pragma once

#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-level.hpp"
#include "lc1/game/character/character-proportions.hpp"
#include "lc1/game/character/equipment.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/continent/identity.hpp"
#include "lc1/game/party/companion-order.hpp"
#include "lc1/game/player/player-id.hpp"
#include "lc1/game/resources/resource-stack.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rfl {
template <typename T> struct Reflector;

template <> struct Reflector<lc1::CharacterLevel> {
    using ReflType = int;

    static lc1::CharacterLevel to(int value) { return value; }

    static int from(lc1::CharacterLevel level) { return level.value(); }
};
} // namespace rfl

namespace lc1 {

// Saves store one record kind per file, for both authored worlds and saved progress.
// The session record stores player-to-character bindings. Records hold keyids where runtime
// objects holds a borrowed pointer, so a file never depends on address or on load order. See
// docs/save-data.md.
struct SerializedFaction {
    std::uint32_t keyid;
    std::string name;
};

struct SerializedEquipment {
    std::uint32_t keyid; // Same identity as Resource, not an instance id.
    EquipmentType type;
    float armor;
};

struct SerializedWeapon {
    std::uint32_t keyid; // Same identity as Resource, not an instance id.
    float attack;
    float range;
    rfl::DefaultVal<ModelConfig> model;
    rfl::DefaultVal<WeaponAction> action{WeaponAction::MeleeAttack};
};

struct SerializedParty {
    std::uint32_t keyid;
    std::uint32_t faction;
    std::uint32_t leader;               // 0 means the party has no leader yet.
    std::vector<std::uint32_t> members; // Ordinary members only; excludes the leader.
    std::vector<std::uint32_t> captives;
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
// An empty player list is valid for an NPC-only world.
struct SerializedSession {
    std::vector<SerializedPlayer> players;
    std::uint32_t example; // 0 means this save has no AI demonstration.
    // Missing in older files. Save resolves it before exposing the bindings.
    rfl::DefaultVal<std::optional<std::vector<AmbientPatrolBinding>>> ambient_patrols{};
};

using SerializedResourceStack = game::ResourceStack;

struct SerializedCharacter {
    std::uint32_t keyid;
    std::string name;
    bool sex;
    int age;
    std::uint32_t party;
    CharacterLevel level;
    // An enum cannot be a YAML mapping key, so reflect-cpp writes each map as a sequence
    // of [key, value] pairs: "- [Head, 10]".
    std::map<EquipmentType, std::uint32_t> equipment;
    std::uint32_t main_hand = 0; // 0 means empty.
    rfl::DefaultVal<ModelConfig> model;
    rfl::DefaultVal<CharacterBody> body;
    rfl::DefaultVal<CharacterProportions> proportions;
    rfl::DefaultVal<float> base_walk_speed{4.5F};
    rfl::DefaultVal<float> run_speed_bonus{4.5F};
    rfl::DefaultVal<float> jump_height{0.5F};
    float x;
    float y;
    float z;
    float body_yaw;
    float look_yaw;
    float look_pitch;
    bool patrol;
    CompanionOrder companion_order = CompanionOrder::None;
    std::uint32_t bag_capacity = game::default_bag_capacity; // Grams.
    std::vector<SerializedResourceStack> bag = {};
    rfl::DefaultVal<float> health_lost{0.0F};
    rfl::DefaultVal<bool> flashlight_on{false};
    rfl::DefaultVal<float> crouch_amount{0};
};

// Complete in-memory world data, validated before writing its separate record files.
struct SerializedWorld {
    ContinentIdentity continent{"present", 1};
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
    explicit Save(std::filesystem::path directory);

    // Names identify one child directory under the save collection.
    static std::filesystem::path slot_directory(std::filesystem::path const &root,
                                                std::string_view name);
    static std::vector<std::string> slots(std::filesystem::path const &root);

    // Validate and stage all record files before replacing the saved files.
    static void write(std::filesystem::path const &directory, SerializedWorld const &world);
    SerializedWorld data() const;

    std::filesystem::path const &directory() const;

    ContinentIdentity const &continent() const;

    std::uint32_t player(PlayerId id) const;

    std::vector<SerializedPlayer> const &players() const;

    // 0 when the save has no AI demonstration; never a valid character keyid.
    std::uint32_t example() const;

    bool has_example() const;
    std::vector<AmbientPatrolBinding> const &ambient_patrols() const;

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
    ContinentIdentity continent_{"present", 1};
    std::unordered_map<std::uint32_t, SerializedFaction> factions_;
    std::unordered_map<std::uint32_t, SerializedEquipment> equipments_;
    std::unordered_map<std::uint32_t, SerializedWeapon> weapons_;
    std::unordered_map<std::uint32_t, SerializedParty> parties_;
    std::unordered_map<std::uint32_t, SerializedCharacter> characters_;
};

} // namespace lc1
