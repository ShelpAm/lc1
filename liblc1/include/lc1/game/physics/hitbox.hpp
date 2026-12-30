#pragma once
#include <glm/vec3.hpp>
#include <optional>

namespace lc1 {
// A world-space box with local half extents and yaw in degrees.
struct Hitbox {
    glm::vec3 center, extent;
    float yaw = 0;
    std::optional<float> intersect(glm::vec3 from, glm::vec3 to, float radius) const;
};
} // namespace lc1
