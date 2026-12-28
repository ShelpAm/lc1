#pragma once

#include "lc1/error.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace lc1::scene {

// Model-local pose. Gameplay Transform keeps its existing degree-based Euler convention.
struct NodeTransform {
    glm::vec3 translation{0.0F};
    glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
    glm::vec3 scale{1.0F};

    glm::mat4 matrix() const;
};

enum class MeshLayer { Shared, Primary, Alternate };

struct ModelNode {
    std::string name{};
    // Indices refer to the owning ModelDefinition. Parents precede children; no parent means a
    // root.
    std::optional<std::size_t> parent_index = std::nullopt;
    NodeTransform transform{};
    std::optional<std::size_t> mesh_index = std::nullopt;
    // A second static mesh can share this node's pose and draw slot.
    std::optional<std::size_t> alternate_mesh_index = std::nullopt;
    // Layer membership is inherited from the authored glTF scene root.
    MeshLayer layer = MeshLayer::Shared;

    // Empty membership is shared by every variant.
    std::vector<std::string> mesh_variants{};

    bool mesh_indices_in_range(std::size_t count) const
    {
        return (!mesh_index || *mesh_index < count) &&
               (!alternate_mesh_index || *alternate_mesh_index < count);
    }
};

} // namespace lc1::scene
