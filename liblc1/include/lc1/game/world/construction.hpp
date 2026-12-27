#pragma once

#include <array>
#include <cstdint>
#include <glm/vec3.hpp>
#include <optional>
#include <rfl/DefaultVal.hpp>
#include <span>
#include <vector>

namespace lc1 {
enum class BuildKind : std::uint8_t {
    Chest,
    Campfire,
    Tent,
    Fence,
    Wall,
    StoneWall,
    Gate,
    WatchPost,
    Beacon,
    Barricade,
    Ditch,
    ArrowTower,
    WallStairs,
    Barracks,
    Stable,
    TrainingGround,
    Armory,
    Granary,
    Keep,
    Bell
};
inline constexpr auto build_kinds = [] {
    std::array<BuildKind, static_cast<unsigned>(BuildKind::Bell) + 1> kinds{};
    for (unsigned i = 0; i < kinds.size(); ++i)
        kinds[i] = static_cast<BuildKind>(i);
    return kinds;
}();

constexpr bool stone_kind(BuildKind kind)
{
    using enum BuildKind;
    return kind == StoneWall || kind == ArrowTower || kind == Keep || kind == Granary ||
           kind == Armory || kind == WallStairs;
}

struct DefenseLayout {
    BuildKind kind;
    float x, z;
    unsigned turns, town;
};

enum class DefensePhase : std::uint8_t { Quiet, Investigate, Alarm, Breach, Retreat };

struct DefenseState {
    unsigned town{}, party{};
    DefensePhase phase{};
    float x{}, z{};
    unsigned suspect{}, guards{}, grain{}, arrows{}, stone{}, repaired{};
    float remaining{}, supply_time{}, drill_time{};
    unsigned breach{};
    bool warned{};
};

struct BuildCost {
    unsigned wood;
    float seconds;
    rfl::DefaultVal<unsigned> stone{0};

    unsigned quantity() const { return wood + stone.value(); }

    bool valid(BuildKind kind) const;
};

struct ConstructionSettings {
    BuildCost chest{2, 5}, campfire{1, 2}, tent{3, 5}, fence{2, 3}, wall{4, 8},
        stone_wall{0, 20, 8}, gate{8, 18}, watch_post{5, 12}, beacon{4, 10}, barricade{3, 6},
        ditch{2, 10}, arrow_tower{0, 40, 16}, wall_stairs{0, 15, 6}, barracks{10, 25},
        stable{6, 15}, training_ground{4, 10}, armory{0, 20, 8}, granary{0, 18, 6}, keep{0, 60, 24},
        bell{3, 8};
    BuildCost cost(BuildKind kind) const;
};

struct BuildBox {
    glm::vec3 min, max;
};

class Continent;
class WorldCollision;
struct CharacterBody;

struct BuildSite {
    unsigned id, party;
    BuildKind kind;
    float x, y, z;
    unsigned turns;
    BuildCost cost;
    unsigned delivered = 0;
    float work = 0;
    static constexpr unsigned chest_capacity = 24;
    std::vector<unsigned> contents{}; // One resource ID per occupied slot.
    std::vector<unsigned> helpers{};

    // A town owns its defenses independently of the party doing the work.
    rfl::DefaultVal<unsigned> town{0};
    rfl::DefaultVal<float> span{10.F};
    rfl::DefaultVal<float> durability{100.F};
    rfl::DefaultVal<float> repair_limit{0.F};

    rfl::DefaultVal<bool> open{false}, lit{false};
    rfl::DefaultVal<std::vector<unsigned>> guards{};

    bool post() const;
    bool storage() const;
    bool can_store(unsigned item_id) const;

    bool stone() const { return stone_kind(kind); }

    glm::vec3 position() const { return {x, y, z}; }

    bool complete() const { return work >= cost.seconds; }

    bool wall() const
    {
        return kind >= BuildKind::Fence && kind != BuildKind::Ditch &&
               kind != BuildKind::TrainingGround;
    }

    bool can_work(unsigned builder_party) const { return town.value() || party == builder_party; }

    bool needs_work() const { return !complete() || (wall() && durability.value() < 100.F); }

    float length() const { return span.value(); }

    unsigned material_id() const;
    unsigned remaining_material() const;
    float remaining_seconds() const;

    float work_limit() const { return cost.seconds * (float(delivered) / cost.quantity()); }

    bool can_progress() const
    {
        return complete() ? durability.value() < repair_limit.value() : work < work_limit();
    }

    void damage(float amount);
    bool supply(unsigned item, unsigned count = 1);
    bool supported(WorldCollision const &collision) const;
    std::vector<BuildBox> merlons() const;
    std::optional<float> intersect(glm::vec3 from, glm::vec3 to, float radius = 0) const;

    BuildBox bounds() const;
    bool reachable(glm::vec3 eye, WorldCollision const &collision) const;
    bool covers(glm::vec3 feet, CharacterBody const &body) const;
};

enum class Placement { Ready, OutOfReach, Uneven, Obstructed };
Placement check_placement(BuildSite &site, glm::vec3 feet, WorldCollision const &collision,
                          std::span<BuildSite const> sites);

struct Construction {
    unsigned next_id = 1;
    std::vector<BuildSite> sites{};
    rfl::DefaultVal<bool> walls_initialized{false};

    rfl::DefaultVal<bool> defenses_initialized{false};
    rfl::DefaultVal<std::vector<DefenseState>> defenses{};

    void seed_defenses(Continent const &continent, ConstructionSettings const &settings);
    void seed_walls(Continent const &continent, BuildCost cost);
    std::vector<BuildBox> collision_boxes() const;
};

enum class BuildAction : std::uint8_t { None, Place, Deliver, Take, Remove, Assign, Operate };

struct BuildInput {
    BuildAction action{};
    unsigned site{};
    BuildKind kind{};
    unsigned turns{};
    glm::vec3 point{};
    bool hammer{};
    unsigned item{};
};
} // namespace lc1
