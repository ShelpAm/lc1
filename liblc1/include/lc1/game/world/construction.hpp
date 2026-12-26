#pragma once

#include <array>
#include <cstdint>
#include <glm/vec3.hpp>
#include <span>
#include <vector>

namespace lc1 {
enum class BuildKind : std::uint8_t { Chest, Campfire, Tent, Fence, Wall };
inline constexpr std::array build_kinds{BuildKind::Chest, BuildKind::Campfire, BuildKind::Tent,
                                        BuildKind::Fence, BuildKind::Wall};

struct BuildCost {
    unsigned wood;
    float seconds;
};

struct ConstructionSettings {
    BuildCost chest{2, 5}, campfire{1, 2}, tent{3, 5}, fence{2, 3}, wall{4, 8};
    BuildCost cost(BuildKind kind) const;
};

struct BuildBox {
    glm::vec3 min, max;
};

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

    glm::vec3 position() const { return {x, y, z}; }

    bool complete() const { return work >= cost.seconds; }

    float work_limit() const { return cost.seconds * (float(delivered) / cost.wood); }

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
};

enum class BuildAction : std::uint8_t { None, Place, Deliver, Take, Remove, Assign };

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
