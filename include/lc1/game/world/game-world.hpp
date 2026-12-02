#pragma once

#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/session/save.hpp"

#include <map>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace lc1 {

struct WorldDefinitions;

struct WorldPlayer {
    Character *character; // Non-null; owned by the world.
    PlayerControls controls;
    Character *interaction_target = nullptr;
};

// Owns the local simulation. No window, renderer, audio or input-device dependencies.
// Owns the roster and its simulation-side character borrows.
class GameWorld {
  public:
    explicit GameWorld(Save const &save, std::filesystem::path const &dialog_catalog,
                       std::filesystem::path const &asset_root = "runtime/assets");

    GameWorld(GameWorld const &) = delete;
    GameWorld &operator=(GameWorld const &) = delete;
    GameWorld(GameWorld &&) = delete;
    GameWorld &operator=(GameWorld &&) = delete;

    ~GameWorld() = default;

    Continent const &continent() const;
    bool transfer_control(PlayerId id, CharacterId target);
    Character &character(CharacterId id);
    Character const &character(CharacterId id) const;
    Faction const &faction(std::uint32_t id) const;

    Character &player(PlayerId id);
    Character const &player(PlayerId id) const;
    Character &spawn_npc(std::uint32_t party_id, CharacterInit config, scene::Transform pose);
    bool remove_npc(CharacterId id);

    std::map<PlayerId, WorldPlayer> const &players() const;

    std::map<std::uint32_t, Party> const &parties() const;

    // Keyid-ordered roster views; invalidated by roster changes.
    std::span<Character *const> characters();
    std::span<Character const *const> characters() const;

    DialogSystem const &dialogs() const;

    Character const *interaction_target(PlayerId id) const;

    // Applies player controls, then physics and interactions; update presentation afterward.
    // Both physics and conversations advance by the same full simulation time.
    void update(float delta_seconds, std::map<PlayerId, PlayerControls> const &inputs,
                std::multimap<PlayerId, EquipmentRequest> const &equipment_requests = {});

    // Discards runtime state and rebuilds from save, **keeping the continent and dialog catalog**.
    // Rejects a different continent identity before clearing existing state.
    // Invalidates all character/dialog borrows. If rebuilding throws, retry load() before use.
    void load(Save const &save);

    SerializedWorld snapshot() const;

    auto const &definitions() const { return definitions_; }

    auto const &equipments() const { return equipments_; }

    auto const &weapons() const { return weapons_; }

  private:
    void apply_equipment(Character &actor, EquipmentRequest const &request);
    void build_world(Save const &save);
    void link_party_members(Save const &save);
    void refresh_character_roster();
    Character *character_by_id(std::uint32_t keyid, std::string_view what) const;
    Character *find_interaction_target(Character &actor, std::span<Character *const> nearby) const;

    std::filesystem::path asset_root_;
    Continent continent_;
    std::shared_ptr<WorldDefinitions const> definitions_;

    std::map<std::uint32_t, std::string> ambient_patrols_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Faction>> factions_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Equipment>> equipments_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Weapon>> weapons_;
    // Interactions borrow dialogs_; clear active sessions before destroying characters.
    DialogSystem dialogs_;
    std::map<std::uint32_t, Party> parties_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Character>> characters_;
    std::unordered_set<std::uint32_t> retired_character_ids_;
    std::vector<Character *> character_roster_;
    // Stable map nodes own the values borrowed by player controllers.
    std::map<PlayerId, WorldPlayer> players_;
    // Destroy controllers before the characters, dialogs and player controls they borrow.
    std::vector<std::unique_ptr<CharacterController>> controllers_;
    Character *example_ = nullptr;
};

} // namespace lc1
