#pragma once

#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/waypoint.hpp"
#include "lc1/game/continent/continent.hpp"

#include <memory>
#include <span>
#include <string_view>

namespace lc1::demo {
glm::vec3 showcase_offset(ContinentIdentity const &identity);
std::vector<ContinentBlock> showcase_blocks();
Continent make_continent(ContinentIdentity const &identity);
std::unique_ptr<AiCharacterController> make_example_controller(Continent const &continent,
                                                               DialogSystem const &dialogs,
                                                               CharacterLookup characters,
                                                               std::span<Character *const> targets,
                                                               glm::vec3 position);
std::vector<Waypoint> ambient_route(Continent const &continent, std::string_view name);
std::unique_ptr<AiCharacterController> make_ambient_controller(Continent const &continent,
                                                               std::string_view route,
                                                               DialogSystem const &dialogs,
                                                               CharacterLookup characters,
                                                               glm::vec3 position);
} // namespace lc1::demo
