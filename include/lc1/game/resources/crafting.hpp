#pragma once

#include "lc1/game/resources/recipe.hpp"

#include <string_view>

namespace lc1::game {
Recipe const &iron_helmet_recipe();
// Process-lifetime definition; nullptr for an unknown ID.
Recipe const *find_recipe(std::string_view id);
} // namespace lc1::game
