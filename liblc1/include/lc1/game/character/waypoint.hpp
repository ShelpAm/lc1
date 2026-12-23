#pragma once

#include <cstdint>
#include <glm/vec3.hpp>

namespace lc1 {

struct Waypoint {
    glm::vec3 position;
    float wait_seconds = 0.0F; // Seconds to stay at this point before moving on.
    bool sprint = false;
    std::uint32_t market = 0; // Counterparty at this stop, zero for no exchange.
    bool sell_grain = false;
};

} // namespace lc1
