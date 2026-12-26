#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <rfl/DefaultVal.hpp>
#include <vector>

namespace lc1 {

enum class TreeSpecies { Oak, Birch, Spruce, Pine, Willow };

struct TreeDefinition {
    static constexpr float default_radius = 0.35F;
    float trunk_radius = default_radius;
    std::uint32_t cuts_required = 4;
    rfl::DefaultVal<float> scale{1.F};
    rfl::DefaultVal<float> yaw{0.F}; // Radians about +Y.
    rfl::DefaultVal<bool> landscape{false};
    rfl::DefaultVal<TreeSpecies> species{TreeSpecies::Oak};
};

struct TreeInstance {
    std::array<float, 3> position{};
    std::uint32_t cuts = 0;
    float fall_time = 0;
    std::array<float, 3> log_offset{};
    rfl::DefaultVal<std::array<float, 3>> ground_offsets{};
    rfl::DefaultVal<bool> pruned{false};
    rfl::DefaultVal<std::array<unsigned, 2>> section_cuts{};
    rfl::DefaultVal<std::array<bool, 3>> collected{};
    rfl::DefaultVal<std::array<bool, 3>> detached{};
};

struct TreeBounds {
    glm::vec3 min, max;
};

enum class TreeInteractionAction { Prune, Cut, Collect };

struct TreeInteraction {
    std::uint32_t tree;
    TreeInteractionAction action;
    unsigned section = 0;
};

// Save and snapshot values. The world owns each tree and its independent state.
struct Tree {
    static constexpr float section_length = 2.16F;
    static constexpr float prune_duration = 2;
    static constexpr float fall_duration = 4; // Authored oak Fell animation.
    std::uint32_t keyid;
    TreeDefinition definition;
    TreeInstance instance;

    glm::vec3 position() const;
    glm::mat4 transform() const;
    glm::vec3 grip_position() const;
    TreeBounds section_bounds(unsigned section) const;
    bool fallen() const;
    bool segmented() const;
    bool section_detached(unsigned section) const;
    glm::vec3 section_position(unsigned section) const;
    std::vector<TreeBounds> collision_boxes() const;
};

} // namespace lc1
