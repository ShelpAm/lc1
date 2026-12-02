#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/continent/patrol-house.hpp"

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

WorldSetup world_setup(ContinentIdentity const &identity)
{
    auto blocks = showcase_blocks();
    auto const offset = showcase_offset(identity);
    for (auto &block : blocks) {
        block.min += offset;
        block.max += offset;
    }
    WorldSetup setup{.continent = Continent::load(identity, blocks),
                     .example_patrol = PatrolSetup{}};
    auto &patrol = *setup.example_patrol;
    if (identity.id == "present") {
        glm::vec3 const square{-3, 0, 34};
        setup.ambient_routes.emplace("village_square",
                                     PatrolSetup{.route = {{square, 2.0F},
                                                           {{-3, 0, 41}, 1.5F},
                                                           {{4, 0, 48}, 2.0F, true},
                                                           {{4, 0, 34}, 1.5F}},
                                                 .arrival_radius = 0.55F,
                                                 .resume_nearest = true});
        patrol.arrival_radius = 0.4F;
        patrol.resume_nearest = true;
        for (auto const position : patrol_house_route())
            patrol.route.push_back(
                {.position = position,
                 .wait_seconds = position == glm::vec3{36, 7.8F, 23} ? 2.0F : 0.0F});
    }
    else {
        auto const spawn = setup.continent.spawn();
        patrol.route = {{.position = spawn + glm::vec3{3.27F, 0, -1.84F}, .wait_seconds = 1.83F},
                        {.position = spawn + glm::vec3{-4.12F, 0, 2.65F}, .wait_seconds = 2.47F},
                        {.position = spawn + glm::vec3{1.58F, 0, 4.03F}, .wait_seconds = 2.92F},
                        {.position = spawn + glm::vec3{-2.96F, 0, -3.41F}, .wait_seconds = 1.61F}};
    }
    if (identity.id == "present") {
        // Out-and-back paths follow the authored road bends; staggered stops keep
        // villagers from moving as one synchronized group.
        setup.ambient_routes.insert({
            {"resident_11",
             {.route = {{{2, 0, 100}, 6}, {{0, 0, 112}, 5}},
              .arrival_radius = 0.35F,
              .resume_nearest = true}},
            {"resident_10",
             {.route = {{{-18, 0, 72}, 10}}, .arrival_radius = 0.35F, .resume_nearest = true}},
            {"resident_6",
             {.route = {{{0, 0, 112}, 3}, {{5, 0, 119}, 0}, {{10, 0, 125}, 8}, {{5, 0, 119}, 0}},
              .arrival_radius = 0.35F,
              .resume_nearest = true}},
            {"resident_7",
             {.route = {{{-13, 0, 110}, 6}, {{-5, 0, 115}, 2}, {{0, 0, 112}, 4}, {{-5, 0, 115}, 0}},
              .arrival_radius = 0.35F,
              .resume_nearest = true}},
            {"resident_8",
             {.route = {{{10, 0, 125}, 5}, {{12, 0, 145}, 2}, {{6, 0, 161}, 7}, {{12, 0, 145}, 0}},
              .arrival_radius = 0.35F,
              .resume_nearest = true}},
            {"resident_9",
             {.route = {{{-8, 0, 183}, 9}, {{-8, 0, 174}, 0}, {{6, 0, 161}, 4}, {{-8, 0, 174}, 0}},
              .arrival_radius = 0.35F,
              .resume_nearest = true}},
        });
        for (auto &[name, patrol] : setup.ambient_routes) {
            for (auto &point : patrol.route)
                point.position.y =
                    *setup.continent.ground_height({point.position.x, point.position.z});
        }
    }
    return setup;
}
} // namespace lc1::demo
