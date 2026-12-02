#pragma once

#include "lc1/game/world/world-setup.hpp"

namespace lc1::demo {
glm::vec3 showcase_offset(ContinentIdentity const &identity);
std::vector<ContinentBlock> showcase_blocks();
WorldSetup world_setup(ContinentIdentity const &identity);
} // namespace lc1::demo
