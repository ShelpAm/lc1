#pragma once
#include "lc1/game/dialog/dialog-line.hpp"
#include "lc1/game/player/action-feedback.hpp"
#include "lc1/game/world/campaign.hpp"
#include "lc1/game/world/construction.hpp"
#include "lc1/game/world/relations.hpp"
#include "lc1/game/world/southfield.hpp"
#include <array>

#include "lc1/game/terrain/hydrology.hpp"

#include "lc1/game/world/dropped-item.hpp"
#include "lc1/game/world/ore-node.hpp"
#include "lc1/game/world/tree.hpp"

#include "lc1/game/character/animation-motion.hpp"
#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/character/character-proportions.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/character/equipment.hpp"
#include "lc1/game/character/model-config.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/player-id.hpp"
#include "lc1/game/player/player-motion.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lc1 {
class GameWorld;

struct CharacterSnapshot {
    // The network AOI covers the entire interval in which a model can stay resident.
    static constexpr float visibility_distance = 500.F;
    static constexpr float residency_margin = 50.F;
    static constexpr float residency_distance = visibility_distance + residency_margin;

    // A tall actor must stay visible far enough away to fit in the camera.
    float visible_range() const
    {
        return std::max(visibility_distance, 3.F * base_body.scaled(proportions).height);
    }

    float resident_range() const { return visible_range() + residency_margin; }

    // Up to two seconds of lead in the direction of travel, bounded to one extra
    // visibility radius for fast vehicles or debug flight.
    float prefetch_range(CharacterSnapshot const &observer) const
    {
        auto const delta = pose.position() - observer.pose.position();
        glm::vec2 const offset{delta.x, delta.z};
        auto const approach =
            glm::dot(offset, observer.horizontal_velocity) / std::max(glm::length(offset), 1.F);
        return visible_range() + 20.F + std::clamp(2.F * approach, 0.F, visibility_distance);
    }

    std::uint32_t keyid;
    std::string name;
    std::string faction;
    CharacterPose pose;
    // Unscaled geometry for presentation. pose.body includes posture and mount collision.
    CharacterBody base_body{};
    std::shared_ptr<ModelConfig const> model;
    std::uint64_t attack_sequence;
    std::uint64_t nod_sequence;
    std::uint64_t hit_sequence = 0;
    float health = 0;
    float max_health = 0;
    bool dead = false;
    float attack_progress = 1;
    AttackDirection attack_direction = AttackDirection::Overhead;
    float attack_phase = 2;
    bool preparing_attack = false;
    std::optional<GuardDirection> guard{};
    std::optional<float> bow_draw{};
    glm::vec3 bow_aim{0, 0, -1};
    float stamina = 1, bow_release = 0;
    unsigned archery = 0;
    std::uint32_t ammo = 0;
    bool ranged = false;
    bool pointing = false;
    glm::vec3 point_direction{0, 0, -1};
    bool running = false;
    bool moving = false;
    glm::vec2 horizontal_velocity{}; // World XZ displacement per second after collision.
    float crouch_amount = 0;
    float prone_amount = 0;
    float reaction_time = combat::death_duration;
    float fall_remaining = 0;
    std::optional<TimedCharacterAnimation> timed_animation;
    // Full world speech; each observer decides whether to show it overhead or in the HUD.
    std::optional<DialogLine> speech;
    std::optional<std::uint32_t> dialog_partner;
    int age;
    int level;
    std::uint32_t party_id;
    CompanionOrder companion_order;
    // Resource IDs resolve in this snapshot's equipment and weapon catalogs.
    std::map<EquipmentType, std::uint32_t> equipment;
    std::optional<std::uint32_t> main_hand;
    game::Bag bag{0};
    bool flashlight_on = false;
    CharacterProportions proportions;
    std::optional<float> hammer_phase{};
};

struct DialogSnapshot {
    CharacterId speaker;
    std::vector<std::string> responses; // Visible choice IDs in input order.
    std::vector<bool> response_enabled{};
};

struct OreHint {
    enum class State { Mine, Collect, Recovering };
    State state;
    float seconds_remaining{};
};

struct PlayerSnapshot {
    CharacterId character_id;
    std::uint64_t input_sequence = 0;
    std::uint64_t input_tick = 0;
    PlayerMotion motion{};
    std::optional<CharacterId> interaction_target{};
    Greeting greeting = Greeting::None;
    std::optional<DialogSnapshot> dialog{};
    std::optional<TreeInteraction> tree_target{};
    std::optional<OrePickup> ore_target{};
    std::optional<std::uint32_t> pickup_resource{};
    std::optional<OreHint> ore_hint{};
    std::optional<ServiceView> service{};
    std::shared_ptr<CampaignView const> campaign{};
    ActionFeedback feedback{};
    std::optional<float> pruning_progress{};
};

struct WorldDefinitions {
    ConstructionSettings construction{};
    std::map<std::uint32_t, Equipment> equipments;
    std::map<std::uint32_t, WeaponDefinition> weapons;
    std::map<std::string, AnimationMotion> motion_profiles;
};

// Values and shared immutable definitions only. Public character state and per-player state have
// separate identities. On the client, distant roster entries omit live gameplay state.
struct WorldSnapshot {
    Relations relations{};
    std::optional<Campaign> campaign{};
    std::map<std::uint32_t, std::string> factions{};
    Terrain terrain{};
    std::shared_ptr<WaterSurface const> water{};
    std::uint64_t ab = 0;
    std::uint64_t tick = 0;
    double simulation_seconds = 0;
    // Unwrapped so interpolation across midnight stays continuous.
    double world_hours = 0;
    float time_rate = 1;
    double time_of_day() const;
    std::vector<CharacterSnapshot> characters{};

    // Full captures store all actors above. Presentation frames share unchanged
    // distant actors and interpolate only the active roster.
    struct Remote {
        static constexpr std::size_t page_size = 64;
        using Page = std::array<std::shared_ptr<CharacterSnapshot const>, page_size>;
        std::shared_ptr<std::vector<std::uint32_t> const> ids;
        std::vector<std::shared_ptr<Page const>> pages;
        std::uint64_t generation{};
    };

    std::shared_ptr<Remote const> remote{};

    std::size_t character_count() const { return remote ? remote->ids->size() : characters.size(); }

    CharacterSnapshot const &character_at(std::size_t index) const;

    // A party without a leader has no single location on the continent.
    struct PartyMarker {
        std::uint32_t party, faction;
        CharacterId leader;
        glm::vec2 position;
        std::size_t roster_size;
        bool operator==(PartyMarker const &) const = default;
    };

    std::shared_ptr<std::vector<PartyMarker> const> party_markers{};
    std::vector<Party> parties{};
    std::vector<BuildSite> sites{};
    std::vector<DefenseState> defenses{};
    std::vector<Tree> trees{};
    std::vector<OreNode> ore_nodes{};
    std::vector<Arrow> arrows{};
    std::vector<DroppedItem> dropped_items{};
    std::map<PlayerId, PlayerSnapshot> players{};
    std::shared_ptr<WorldDefinitions const> definitions;

    CharacterSnapshot const &character(CharacterId id) const;
    CharacterSnapshot const &player(PlayerId id) const;
    // Nearest active local alert shared by the HUD and alarm sound.
    DefenseState const *nearest_defense(glm::vec3 observer) const;
    // A bound observer is always in the detailed array, never in a shared remote page.
    CharacterSnapshot &local_player(PlayerId id);
    // Resolve a confirmed impact against the final displayed pose, including local look input.
    DroppedItem placed_arrow(DroppedItem arrow) const;
    Party const &party(std::uint32_t id) const;
    bool controlled(CharacterId id) const;
    bool can_manage_equipment(PlayerId player, CharacterSnapshot const &target) const;
};

// Presentation only: interpolate poses of characters present in both keyid-sorted snapshots.
// Discrete state and tick acknowledgements come from current. Alpha is in [0, 1].
WorldSnapshot interpolate_world(WorldSnapshot const &previous, WorldSnapshot const &current,
                                float alpha);

WorldSnapshot capture_world(GameWorld const &world, float time_rate = 1,
                            WorldSnapshot const *previous = nullptr);
} // namespace lc1
