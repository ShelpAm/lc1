#pragma once
#include "lc1/game/player/action-feedback.hpp"

#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/drop-request.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/session/save.hpp"

#include <map>
#include <memory>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace lc1 {

struct WorldDefinitions;
struct WorldSnapshot;
struct BatchWorkers;

struct TreePruning {
    std::uint32_t tree;
    glm::vec3 position;
    std::uint64_t attack_sequence;
    float elapsed = 0;
};

struct WorldPlayer {
    Character *character; // Non-null; owned by the world.
    PlayerControls controls;
    Character *interaction_target = nullptr;
    std::optional<TreeInteraction> tree_target{};
    std::optional<OrePickup> ore_target{};
    std::optional<std::uint32_t> pickup_resource{};
    std::optional<TreePruning> pruning{};
    std::optional<ServiceView> service{};
    ActionFeedback feedback{};
    std::optional<std::uint64_t> sleep_hit{};
    float feedback_seconds = 0;
};

// Owns the local simulation. No window, renderer, audio or input-device dependencies.
// Owns the roster and its simulation-side character borrows.
class GameWorld {
  public:
    explicit GameWorld(Save const &save, std::filesystem::path const &dialog_catalog,
                       std::filesystem::path const &server_root,
                       std::span<ContinentBlock const> spawn_blocks = {},
                       SimulationSettings settings = {});

    GameWorld(GameWorld const &) = delete;
    GameWorld &operator=(GameWorld const &) = delete;
    GameWorld(GameWorld &&) = delete;
    GameWorld &operator=(GameWorld &&) = delete;

    ~GameWorld();

    Continent const &continent() const;

    auto const &water() const { return hydrology_.surface(); }

    Terrain const &terrain() const { return terrain_; }

    std::vector<ChunkCoord> edit_terrain(TerrainEdit const &edit);
    bool transfer_control(PlayerId id, CharacterId target);
    Character &character(CharacterId id);
    Character const &character(CharacterId id) const;

    Relations const &relations() const { return relations_; }

    auto const &factions() const { return factions_; }

    bool is_hostile(Character const &observer, Character const &target) const;
    Faction const &faction(std::uint32_t id) const;

    Character &player(PlayerId id);
    Character const &player(PlayerId id) const;
    Character &spawn_npc(std::uint32_t party_id, CharacterInit config, scene::Transform pose);
    bool remove_npc(CharacterId id);

    std::map<PlayerId, WorldPlayer> const &players() const;

    std::map<std::uint32_t, Party> const &parties() const;

    // Keyid-ordered roster views; invalidated by roster changes.
    // Number of columns that used shared motion during the last tick.
    std::size_t marching_columns() const;

    std::size_t scheduled_count() const { return scheduled_.size(); }

    std::span<Character *const> characters();
    std::span<Character const *const> characters() const;

    DialogSystem const &dialogs() const;

    Character const *interaction_target(PlayerId id) const;

    // Applies player controls, then physics and interactions; update presentation afterward.
    // Both physics and conversations advance by the same full simulation time.
    void update(float delta_seconds, std::map<PlayerId, PlayerControls> const &inputs,
                std::multimap<PlayerId, EquipmentRequest> const &equipment_requests = {},
                std::multimap<PlayerId, DropRequest> const &drop_requests = {});

    // Discards runtime state and rebuilds from save, **keeping the continent and dialog catalog**.
    // Rejects a different continent identity before clearing existing state.
    // Invalidates all character/dialog borrows. If rebuilding throws, retry load() before use.
    void load(Save const &save);

    double local_hour() const { return local_hour_; }

    void set_local_hour(double hour) { local_hour_ = hour; }

    SerializedWorld snapshot() const;

    // Establish the presentation roster before starting the fixed-step clock.
    // This does not advance world time or execute controller actions.
    WorldSnapshot initial_snapshot(float time_rate = 1);

    std::span<Tree const> trees() const;

    std::span<OreNode const> ore_nodes() const { return ore_nodes_; }

    std::span<Arrow const> arrows() const { return arrows_; }

    std::span<DroppedItem const> dropped_items() const { return dropped_items_; }

    auto const &definitions() const { return definitions_; }

    auto const &equipments() const { return equipments_; }

    auto const &weapons() const { return weapons_; }

  private:
    ActionResult apply_equipment(Character &actor, EquipmentRequest const &request);
    void build_world(Save const &save);
    void link_party_members(Save const &save);
    void refresh_character_roster();
    ActionResult issue_formation(Character &leader, FormationRequest const &request);
    bool aim_bow(Character &shooter, Character const &target, WorldCollision const &collision,
                 bool lob = false);
    void archer_loadout(Character &actor, float distance);
    void update_arrows(float dt);
    void update_formations(float delta_seconds);
    void update_combat(float delta_seconds);
    friend WorldSnapshot capture_world(GameWorld const &, float, WorldSnapshot const *);
    void schedule_characters(float delta_seconds, bool initial = false);
    void schedule_marches(float dt);
    void index_characters(bool rebuild);
    std::size_t bucket(int x, int z) const;
    std::vector<Character *> characters_in(GroundBounds area) const;
    Character *character_by_id(std::uint32_t keyid, std::string_view what) const;
    Character *find_interaction_target(Character &actor, std::span<Character *const> nearby) const;

    void advance_southfield();
    void settle_market_visits();
    std::vector<CharacterId> traders_;
    void visit_southfield(WorldPlayer &player, float delta_seconds);
    std::optional<Southfield> southfield_;
    double local_hour_;
    MotionProfiles motion_profiles_;
    Continent continent_;
    Terrain terrain_;
    Terrain motion_terrain_;
    std::vector<glm::vec3> motion_boxes_;
    std::uint64_t geometry_revision_ = 1;
    SimulationSettings const settings_;
    Hydrology hydrology_;
    std::vector<Tree> trees_;
    std::vector<OreNode> ore_nodes_;
    std::vector<Arrow> arrows_;
    std::uint64_t impact_serial_ = 0;
    std::vector<DroppedItem> dropped_items_;
    std::shared_ptr<WorldDefinitions const> definitions_;

    std::map<std::uint32_t, std::string> ambient_patrols_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Faction>> factions_;
    using Relation = std::pair<std::uint32_t, std::uint32_t>;
    Relations relations_;
    std::map<Relation, float> warnings_;
    // Directed (victim, attacker) contacts that do not implicate the attacker's party.
    std::map<Relation, float> member_threats_;
    bool threatens_member(Party const &party, Character const &target) const;
    ActionResult apply_social(Character &actor, SocialRequest request);
    void resolve_hit(Character &attacker, Character &victim, float damage);
    bool enforces(Character const &actor, Character const &other) const;
    bool raiding(Character const &actor, Character const &other) const;
    void change_relation(FactionRelation relation);

    struct PartyConflict {
        float lost_contact = 0;
    };

    std::map<Relation, PartyConflict> conflicts_;

    struct Retaliation {
        CharacterId shooter;
        double until;
    };

    // Only the wounded raider can pursue this shooter beyond the camp.
    std::map<std::uint32_t, Retaliation> retaliations_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Equipment>> equipments_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Weapon>> weapons_;
    // Interactions borrow dialogs_; clear active sessions before destroying characters.
    DialogSystem dialogs_;
    std::map<std::uint32_t, Party> parties_;
    std::unordered_map<std::uint32_t, std::unique_ptr<Character>> characters_;
    std::unordered_set<std::uint32_t> retired_character_ids_;
    std::vector<Character *> character_roster_;

    // Entries follow the same stable keyid order as the authoritative roster.
    struct Schedule {
        glm::vec2 position{};
        float pending{};
        float half_width{};
        bool local{}, immediate{}, neighbour{};
        std::uint32_t id{};
        Party const *party{};
        std::size_t next{}, bucket{};
        bool dormant{}, isolated{};
        std::size_t guide{};
        bool separated{};
        bool asleep{};
        bool marching{}, outside{}, due{};
    };

    struct Column {
        std::vector<std::size_t> members;
        glm::vec2 velocity{};
        float radius{};
        double deadline{};
        bool contact{};
        bool arriving{};
        std::uint64_t geometry{};
        std::size_t target{};
        std::vector<glm::vec3> positions;
    };

    // Indexed by the leader's roster slot. Structural changes invalidate slots.
    std::map<std::size_t, Column> columns_;
    std::set<std::pair<double, std::size_t>> march_events_;
    std::vector<std::size_t> escorts_;
    std::unique_ptr<BatchWorkers> workers_;
    std::vector<Schedule> schedule_;
    std::vector<std::size_t> scheduled_, wake_queue_;
    std::shared_ptr<std::vector<std::uint32_t> const> roster_ids_;
    std::uint64_t schedule_generation_{};

    std::vector<std::size_t> buckets_;
    float cell_size_{}, max_half_width_{};
    std::vector<Character *> active_;
    std::vector<float> movement_steps_;
    std::vector<std::size_t> active_indices_;

    struct RemoteStep {
        Character *actor;
        float elapsed;
    };

    std::vector<RemoteStep> remote_steps_;
    double schedule_time_{};
    // Stable map nodes own the values borrowed by player controllers.
    std::map<PlayerId, WorldPlayer> players_;
    // Destroy controllers before the characters, dialogs and player controls they borrow.
    std::vector<std::unique_ptr<CharacterController>> controllers_;
    Character *example_ = nullptr;
};

} // namespace lc1
