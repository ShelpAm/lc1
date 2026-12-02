#include "lc1/game/debug/world-setup.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/patrol-house.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"

#include <map>
#include <utility>

namespace lc1::demo {
glm::vec3 showcase_offset(ContinentIdentity const &identity)
{
    return identity.id == "present" ? glm::vec3{-120, 0, 0} : glm::vec3{0};
}

std::vector<ContinentBlock> showcase_blocks()
{
    // Leave x in [-5.5, 5.5] and the original city/village road completely open.
    // Low display plinths have walkable tops; the tall back walls and dividers do not.
    auto block = [](glm::vec3 min, glm::vec3 max, bool walkable_top) {
        return ContinentBlock{min, max, ContinentSurface::Stone, true, walkable_top};
    };
    std::vector<ContinentBlock> blocks{block({-21, 0, -18}, {-5.5F, 0.8F, -14}, true),
                                       block({-21, 0, -19}, {-5.5F, 7.1F, -18.5F}, false),
                                       block({6, 0, -18}, {21, 0.8F, -14}, true),
                                       block({6, 0, -19}, {21, 4.4F, -18.5F}, false),
                                       block({6, 0, -11}, {21, 0.8F, -7}, true),
                                       block({-21, 0, -11}, {-5.5F, 0.8F, -7}, true)};
    for (float const x : {-13.0F, 13.0F}) {
        blocks.push_back(block({x - 6, 0, -4}, {x + 6, 0.75F, 6}, true));
        blocks.push_back(block({x - 7.5F, 0, 12}, {x + 7.5F, 0.8F, 18}, true));
        blocks.push_back(block({x - 7.5F, 0, 11.4F}, {x + 7.5F, 5.9F, 11.8F}, false));
    }
    return blocks;
}

Continent make_continent(ContinentIdentity const &identity)
{
    auto blocks = showcase_blocks();
    auto const offset = showcase_offset(identity);
    for (auto &block : blocks) {
        block.min += offset;
        block.max += offset;
    }
    return Continent::load(identity, blocks);
}

std::unique_ptr<AiCharacterController> make_example_controller(Continent const &continent,
                                                               DialogSystem const &dialogs,
                                                               CharacterLookup characters,
                                                               std::span<Character *const> targets,
                                                               glm::vec3 position)
{
    std::vector<Waypoint> route;
    if (continent.identity().id == "present") {
        for (auto const point : patrol_house_route())
            route.push_back({.position = point,
                             .wait_seconds = point == glm::vec3{36, 7.8F, 23} ? 2.0F : 0.0F});
        return std::make_unique<DemoAiCharacterController>(dialogs, std::move(characters), targets,
                                                           std::move(route), 0.4F, position);
    }
    auto const spawn = continent.spawn();
    route = {{.position = spawn + glm::vec3{3.27F, 0, -1.84F}, .wait_seconds = 1.83F},
             {.position = spawn + glm::vec3{-4.12F, 0, 2.65F}, .wait_seconds = 2.47F},
             {.position = spawn + glm::vec3{1.58F, 0, 4.03F}, .wait_seconds = 2.92F},
             {.position = spawn + glm::vec3{-2.96F, 0, -3.41F}, .wait_seconds = 1.61F}};
    return std::make_unique<DemoAiCharacterController>(dialogs, std::move(characters), targets,
                                                       std::move(route));
}

std::vector<Waypoint> ambient_route(Continent const &continent, std::string_view name)
{
    // Out-and-back paths follow the authored road bends; staggered stops keep
    // villagers from moving as one synchronized group.
    static std::map<std::string_view, std::vector<Waypoint>> const routes{
        {"village_square",
         {{{-3, 0, 34}, 2}, {{-3, 0, 41}, 1.5F}, {{4, 0, 48}, 2, true}, {{4, 0, 34}, 1.5F}}},
        {"resident_11", {{{2, 0, 100}, 6}, {{0, 0, 112}, 5}}},
        {"resident_10", {{{-18, 0, 72}, 10}}},
        {"resident_6", {{{0, 0, 112}, 3}, {{5, 0, 119}, 0}, {{10, 0, 125}, 8}, {{5, 0, 119}, 0}}},
        {"resident_7",
         {{{-13, 0, 110}, 6}, {{-5, 0, 115}, 2}, {{0, 0, 112}, 4}, {{-5, 0, 115}, 0}}},
        {"resident_8", {{{10, 0, 125}, 5}, {{12, 0, 145}, 2}, {{6, 0, 161}, 7}, {{12, 0, 145}, 0}}},
        {"resident_9", {{{-8, 0, 183}, 9}, {{-8, 0, 174}, 0}, {{6, 0, 161}, 4}, {{-8, 0, 174}, 0}}},
    };
    auto const found = routes.find(name);
    if (continent.identity().id != "present" || found == routes.end())
        fail("unknown ambient patrol '{}' on continent '{}'", name, continent.identity().id);
    auto route = found->second;
    for (auto &point : route)
        point.position.y = *continent.ground_height({point.position.x, point.position.z});
    return route;
}

std::unique_ptr<AiCharacterController>
make_ambient_controller(Continent const &continent, std::string_view route,
                        DialogSystem const &dialogs, CharacterLookup characters, glm::vec3 position)
{
    return std::make_unique<PatrolAiCharacterController>(
        dialogs, std::move(characters), ambient_route(continent, route),
        route == "village_square" ? 0.55F : 0.35F, position);
}
} // namespace lc1::demo
