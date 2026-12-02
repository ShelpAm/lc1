#pragma once

#include <glm/vec3.hpp>

namespace lc1 {

struct Waypoint {
    glm::vec3 position;
    float wait_seconds = 0.0F; // Seconds to stay at this point before moving on.
    bool sprint = false;
};

} // namespace lc1
