#pragma once
#include "lc1/game/ai/context.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/action-feedback.hpp"
#include "lc1/game/world/campaign.hpp"

#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/drop-request.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/session/save.hpp"

#include <deque>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace lc1 {

struct WorldDefinitions;
struct WorldSnapshot;
struct CharacterSnapshot;
struct BatchWorkers;
class PatrolAiCharacterController;

struct TreePruning {
    std::uint32_t tree;
    glm::vec3 position;
    std::uint64_t attack_sequence;
    float elapsed = 0;
};

struct WorldPlayer {
    Character *character{}; // Non-null while bound; owned by the world.
    PlayerControls controls;
    Character *interaction_target = nullptr;
    Greeting greeting = Greeting::None;
    double greeting_until{};
    std::set<CharacterId> greeted{};
    std::optional<TreeInteraction> tree_target{};
    std::optional<OrePickup> ore_target{};
    std::optional<std::uint32_t> pickup_resource{};
    std::optional<TreePruning> pruning{};
    std::optional<ServiceView> service{};
    ActionFeedback feedback{};
    std::optional<std::uint64_t> sleep_hit{};
    float feedback_seconds = 0;
    bool saved_binding = false; // Only explicit offline scenario bindings persist.
    // The world's NPC controller stays alive while a player controls its character.
    CharacterController *npc_controller{};
    std::unique_ptr<PlayerCharacterController> controller{};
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
    void release_control(PlayerId id);
    Character &character(CharacterId id);
    Character const &character(CharacterId id) const;

    auto const &campaign() const { return campaign_; }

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

    // External clock: use the supplied endpoint until the driver supplies the next one.
    void set_local_hour(double hour) { supplied_hour_ = hour; }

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
    void sync_structures();
    void drop_contents(BuildSite &site);
    bool dig_ditch(BuildSite const &site);
    void operate_defense(BuildSite &site, Character &actor, BuildAction action);
    void alert_defense(BuildSite const &site, Character const &attacker);
    void update_defenses(float dt);
    void seed_garrison();
    std::map<unsigned, GuardDuty> guard_orders_;
    std::map<unsigned, CharacterId> repairers_;

    struct GuardRoute {
        glm::vec3 goal{};
        std::vector<glm::vec2> path;
        std::uint64_t revision{};
        double retry{};
    };

    std::map<unsigned, GuardRoute> guard_routes_;
    void post_guard(Character &guard, glm::vec3 goal, bool run, WorldCollision const &collision);
    bool set_gate(BuildSite &site, bool open);
    DefenseState &defense_for(BuildSite const &site);
    void check_building_support();
    void construct(float dt);
    Construction construction_;
    std::map<unsigned, float> hammer_phases_;
    ActionResult apply_equipment(Character &actor, EquipmentRequest const &request);
    void build_world(Save const &save);
    void populate_demo();
    void link_party_members(Save const &save);
    void refresh_character_roster();
    std::vector<std::uint32_t> &edit_roster_ids();
    ActionResult issue_formation(Character &leader, FormationRequest const &request);
    friend class AiContext;
    void prepare_combat(float delta_seconds, WorldCollision const &collision);
    void decide_characters(float dt, CharacterGrid &grid, std::span<CharacterObstacle> bodies);
    void execute_characters(float dt, CharacterGrid &grid, std::span<CharacterObstacle> bodies);
    void advance_obstacles(float dt);
    void update_arrows(float dt);
    static std::span<Character *const> nearby_x(std::span<Character *const> by_x, float lower,
                                                float upper);
    void resolve_attacks(std::span<Character *const> by_x);
    double settle_calendar(double start_hour, float dt);
    void advance_lodging(float dt);
    std::vector<DroppedItem>::iterator select_pickup(WorldPlayer &player,
                                                     WorldCollision const &collision);
    std::vector<DialogPlayer>
    process_interactions(float dt, std::span<Character *const> by_x,
                         std::multimap<PlayerId, EquipmentRequest> const &equipment_requests,
                         std::multimap<PlayerId, DropRequest> const &drop_requests);
    void update_formations(float delta_seconds);
    bool formation_enemy(Formation const &group, Character const &leader,
                         Character const &other) const;
    friend WorldSnapshot capture_world(GameWorld const &, float, WorldSnapshot const *);
    void schedule_characters(float delta_seconds, bool initial = false);
    void schedule_marches(float dt);
    void index_characters(bool rebuild);
    std::size_t bucket(int x, int z) const;
    std::vector<Character *> characters_in(GroundBounds area) const;
    Character *character_by_id(std::uint32_t keyid, std::string_view what) const;
    Character *find_interaction_target(Character &actor, std::span<Character *const> nearby) const;
    void update_greeting(WorldPlayer &player, WorldCollision const &collision);

    void advance_southfield(double hour);
    void update_news();
    void record_robbery(Character const &attacker, Character const &victim);
    DialogBulletin bulletin(Bulletin topic, Character const &speaker,
                            Character const &listener) const;
    void settle_market_visits();
    std::vector<CharacterId> traders_;
    std::map<CharacterId, Caravan> caravans_;
    void trade_caravan(Character &trader, Character &vendor, PatrolAiCharacterController &route,
                       Caravan &caravan);
    void visit_southfield(WorldPlayer &player, float delta_seconds);
    std::optional<Southfield> southfield_;
    double local_hour_;
    std::optional<double> supplied_hour_;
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
    std::optional<Campaign> campaign_;
    std::map<HorseId, MountMotion> mount_motion_;
    MountMotion &add_mount_motion(Horse const &horse);
    std::vector<glm::vec3> horse_moves_;
    void decide_horses(float dt, WorldCollision const &collision);
    void update_horses(float dt, CharacterGrid &grid, std::span<CharacterObstacle> bodies);
    void hit_horse(Character &attacker, Horse &horse, float damage);
    void unseat(Horse &horse, Character &rider, bool thrown);
    ActionResult apply_campaign(Character &actor, SocialRequest request);
    ActionResult escape(Character &actor, WorldCollision const &collision);
    ActionResult ride(Character &actor, WorldCollision const &collision);
    ActionResult buy_horse(Character &actor, Character &vendor);
    ActionResult manage_farm(Character &actor, Character &vendor, Holding &market,
                             SocialAction action);
    ActionResult apply_bounty(Character &actor, Character const &issuer, DialogBounty const &offer,
                              WorldCollision const &collision);
    void discuss_market(Dialog &dialog, WorldCollision const &collision);
    ActionResult ransom(Character &actor, Character &other, Character &broker);
    ActionResult apply_nearby(Character &actor, Character &other, SocialRequest request);
    OutpostView outpost_view(Character const &actor, Outpost const &camp) const;
    CampaignView campaign_view(Character const &actor,
                               std::span<CharacterSnapshot const> nearby) const;
    ActionResult market_status(Character const &actor, Character const &vendor) const;
    ActionResult market_access(Character const &actor, Character const &vendor,
                               WorldCollision const &collision) const;
    TradePrice grain_price(Character const &vendor) const;
    std::optional<TradePrice> trade_price(Character const &actor, Character const &vendor,
                                          game::ResourceDefinition const &item) const;
    ServiceResult trade(Character &actor, Character &vendor, game::ResourceDefinition const &item,
                        bool buy);
    ActionResult deliver(Character &actor, Character &vendor, Holding const &market);
    bool garrison(Party const &owner, RaidZone const &zone) const;
    std::optional<glm::vec3> beside_horse(Character const &actor, bool buying) const;
    void advance_campaign(double from, double to);
    Quest &open_quest(unsigned actor, QuestKind kind, unsigned target, QuestStage first,
                      unsigned reward = 0, unsigned issuer = 0);
    void update_journal();
    void market_day(Character &vendor, Holding const &market, unsigned day);
    std::optional<TradePrice> local_price(Character const &vendor, Holding const &market,
                                          game::ResourceDefinition const &item) const;
    void campaign_hit(Character &attacker, Character &victim, float &damage);
    std::map<Relation, float> warnings_;
    // Directed (victim, attacker) contacts that do not implicate the attacker's party.
    std::map<Relation, float> member_threats_;
    bool threatens_member(Party const &party, Character const &target) const;
    ActionResult apply_social(Character &actor, SocialRequest request);
    void resolve_hit(Character &attacker, Character &victim, float damage);
    bool enforces(Character const &actor, Character const &other) const;
    bool raiding(Character const &actor, Character const &other) const;
    void change_relation(FactionRelation relation);

    static constexpr float combat_contact_seconds = 10;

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
    // Published snapshots share this index until the next roster edit.
    std::shared_ptr<std::vector<std::uint32_t>> roster_ids_;
    std::uint64_t schedule_generation_{};

    std::vector<std::size_t> buckets_;
    float cell_size_{}, max_half_width_{};
    AiContext ai_;
    std::vector<Contact> contacts_;

    struct PerceptionBuffer {
        Observation view{};
        std::vector<Candidate> candidates;
        std::vector<Party const *> opposition;
        std::vector<Relation> conflicts, threats;
    };

    std::vector<PerceptionBuffer> observations_;
    void gather(Character const &actor, PerceptionBuffer &buffer, WorldCollision const &collision);
    std::deque<Attackers> formation_approaches_;
    std::vector<Relation> personal_targets_;

    struct MemberThreat {
        std::uint32_t party, attacker, victim;
        auto operator<=>(MemberThreat const &) const = default;
    };

    std::vector<MemberThreat> threats_;
    bool peace_{};
    std::vector<CharacterIntent> intents_;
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
