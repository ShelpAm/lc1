#pragma once

#include "lc1/game/character/waypoint.hpp"
#include "lc1/game/continent/continent.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace lc1 {

// Explicit scenario inputs, independent of presentation and device resources.
struct PatrolSetup {
    std::vector<Waypoint> route;
    float arrival_radius = 0.5F;
    bool resume_nearest = false;
};

struct WorldSetup {
    Continent continent;
    std::optional<PatrolSetup> example_patrol;
    std::map<std::string, PatrolSetup> ambient_routes{};
};

} // namespace lc1
