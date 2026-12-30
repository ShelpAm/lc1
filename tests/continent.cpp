#include "lc1/game/continent/continent.hpp"
#include "character-input.hpp"
#include "lc1/game/camera/oblique-camera-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/continent/terrain-lod.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/scene/camera.hpp"
#include "support/check.hpp"
#include "support/valley.hpp"
#include <format>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace tests {

bool near(float a, float b)
{
    return std::abs(a - b) < 0.001F;
}

lc1::ContinentData flat_world()
{
    return {
        .origin = {-32.0F, -32.0F},
        .tile_size = 16.0F,
        .tiles = std::vector(4, std::vector<lc1::TileData>(4)),
        .spawn = {0.0F, 0.0F, 0.0F},
        .patches = {},
        .blocks = {},
        .regions = {{lc1::RegionId{1}, "Plain", lc1::RegionType::Plain},
                    {lc1::RegionId{2}, "Sea", lc1::RegionType::Sea}},
        .locations = {},
        .roads = {},
    };
}

void grid_and_terrain()
{
    auto data = flat_world();
    data.tiles[2][3].region = lc1::RegionId{2};
    lc1::Continent const world{std::move(data)};
    check(world.rows() == 4 && world.columns() == 4, "grid dimensions");
    check(!world.tile_at({-32.01F, 0.0F}), "negative out-of-bounds query");
    check(!world.tile_at({32.0F, 0.0F}), "upper bound is exclusive");
    check(world.tile_at({std::nextafter(32.0F, 0.0F), 0.0F}).has_value(),
          "a point immediately inside the upper bound remains a valid query");
    check(world.region_at({16.0F, 0.0F})->type == lc1::RegionType::Sea, "tile/region lookup");
    check(!world.ground_height({17.0F, 1.0F}), "sea is not walkable");
    auto const shore = lc1::WorldCollision{world}.move({0, 0, 1}, {100, 0}, 0.3F, 1.8F);
    check(near(shore.x, 15.7F), "movement stops at shoreline with body clearance");
    auto const edge = lc1::WorldCollision{world}.move({0, 0, -10}, {-100, 0}, 0.3F, 1.8F);
    check(near(edge.x, -31.7F), "body stays within continent bounds");

    data = flat_world();
    data.tiles[1].pop_back();
    bool rejected = false;
    try {
        lc1::Continent invalid{std::move(data)};
    }
    catch (std::exception const &) {
        rejected = true;
    }
    check(rejected, "ragged terrain grid must be rejected");
}

void collision_and_sliding()
{
    auto data = flat_world();
    data.blocks.push_back({{5, 0, -20}, {5.1F, 4, 20}});
    lc1::Continent const world{std::move(data)};
    auto const hit = lc1::WorldCollision{world}.move({0, 0, 0}, {100, 0}, 0.3F, 1.8F);
    check(near(hit.x, 4.7F), "high-speed sweep must not tunnel through thin walls");
    auto const slide = lc1::WorldCollision{world}.move({0, 0, 0}, {10, 4}, 0.3F, 1.8F);
    check(near(slide.x, 4.7F) && near(slide.z, 4.0F), "diagonal movement slides along wall");
    auto const away = lc1::WorldCollision{world}.move(slide, {-2, 0}, 0.3F, 1.8F);
    check(near(away.x, 2.7F), "contact must allow movement away from the wall");
    auto const tangent = lc1::WorldCollision{world}.move(hit, {0, 8}, 0.3F, 1.8F);
    check(near(tangent.z, 8.0F), "contact must allow tangential movement");

    lc1::WorldCollision const collision{world};
    lc1::CharacterBody const body;
    glm::vec3 feet{5.05F, 5, 0};
    lc1::CharacterMotion motion{collision, body, feet};
    motion.update(1.F, collision, body, feet, {0, 0, 1});
    check(motion.on_ground() && near(feet.y, 4.F) && feet.z > 0.F,
          "landing and moving along a solid box needs no explicit top flag");

    data = flat_world();
    data.blocks.push_back({{5, 0, -20}, {6, 4, 20}});
    data.blocks.push_back({{-20, 0, 5}, {20, 4, 6}});
    lc1::Continent const corner{std::move(data)};
    auto const stopped = lc1::WorldCollision{corner}.move({0, 0, 0}, {10, 10}, 0.3F, 1.8F);
    check(near(stopped.x, 4.7F) && near(stopped.z, 4.7F), "two contact planes stop at corner");
    check(lc1::WorldCollision{corner}.can_stand(stopped, 0.3F, 1.8F),
          "corner resolution leaves a valid body");

    data = flat_world();
    data.blocks.push_back({{-2, 2, -2}, {2, 5, -1}});
    lc1::Continent const lintel{std::move(data)};
    check(near(lc1::WorldCollision{lintel}.move({0, 0, 2}, {0, -6}, 0.3F, 1.8F).z, -4),
          "player passes below an overhead lintel");
    check(near(lc1::WorldCollision{lintel}.move({0, 0, 2}, {0, -6}, 0.3F, 2.5F).z, -0.7F),
          "a taller body collides with the same lintel");
}

void blocked_motion()
{
    using namespace lc1;
    Continent const world{flat_world()};
    CharacterBody const body{.half_width = .25F};
    CharacterObstacle obstacle{{4.25F, 0, 0}, .25F, body.height};
    CharacterGrid grid{std::span{&obstacle, 1}, 1};
    WorldCollision const collision{world, {}, {}, nullptr, {}, &grid};
    glm::vec3 feet{3.75F, 0, 0};
    CharacterMotion motion{collision, body, feet, {.max_step_seconds = 1. / 64}};
    motion.update(.25F, collision, body, feet, {4, 0, 0});
    check(feet.x == 3.75F && motion.on_ground(),
          "a neighbour across a cell boundary blocks every substep");
    grid.publish(0, {{9, 0, 0}, .25F, body.height});
    motion.update(.25F, collision, body, feet, {4, 0, 0});
    check(feet.x == 4.75F, "motion resumes immediately when the neighbour changes cells");
}

void segment_collision_candidates()
{
    using namespace lc1;
    auto data = flat_world();
    data.origin = {-256, -256};
    data.tiles = std::vector(32, std::vector<TileData>(32));
    for (int z = -80; z <= 80; z += 16)
        for (int x = -80; x <= 80; x += 16) {
            glm::vec3 const p{float(x), 0, float(z)};
            data.blocks.push_back({p - glm::vec3{.5F, 0, 1.F}, p + glm::vec3{1, 3, .5F}});
            data.blocks.push_back({p + glm::vec3{4, 0, 4}, p + glm::vec3{8, 3, 8},
                                   ContinentSurface::Stone, false, true});
        }
    Continent const world{std::move(data)};
    WorldCollision const collision{world};
    // Flat, bare ground below the rays. Use every solid block as an independent oracle.
    auto compare = [&](glm::vec3 from, glm::vec3 to, float radius) {
        bool blocked = false;
        float nearest = 1;
        for (auto const &block : world.blocks()) {
            if (!block.solid)
                continue;
            if (auto hit = segment_box_fraction(from, to, block.min - radius, block.max + radius)) {
                blocked = true;
                nearest = std::min(nearest, *hit);
            }
        }
        check(collision.segment_blocked(from, to, radius) == blocked,
              "indexed line of sight agrees with all solid boxes including endpoint hits");
        if (radius > 0)
            check(collision.camera_fraction(from, to, radius) == nearest,
                  "camera finds the first expanded box across tile boundaries");
    };
    compare({-3, 1, 0}, {-.5F, 1, 0}, 0);
    compare({0, 1, 0}, {0, 1, 0}, .3F);
    compare({3, 1, 6}, {9, 1, 6}, .1F);
    compare({-90, 1, 0}, {90, 1, 0}, .3F);
    compare({2, 1, 16}, {41, 1, 16}, .1F);
    compare({2, 1, 20}, {41, 1, 20}, .1F);
    compare({-300, 1, 16}, {-64, 1, 16}, 0);
    compare({-4, 1, .75F}, {4, 1, .75F}, .25F);
    std::mt19937 rng{47};
    std::uniform_real_distribution<float> pos{-88, 88}, delta{-12, 12};
    for (int i = 0; i < 2000; ++i) {
        glm::vec3 const from{pos(rng), 1, pos(rng)};
        compare(from, from + glm::vec3{delta(rng), 0, delta(rng)}, i % 2 ? 0.F : .3F);
    }
}

void terrain_collision_candidates()
{
    auto grid_data = flat_world();
    grid_data.origin = {-512, -384};
    grid_data.tiles = std::vector(48, std::vector<lc1::TileData>(64));
    auto reference_data = grid_data;
    // The reference uses the original all-blocks sweep, so it cannot accidentally
    // share a bug in the new terrain candidate selection.
    for (int z = 0; z < 48; ++z) {
        for (int x = 0; x < 64; ++x) {
            if ((x * 7 + z * 11) % 13 != 0 || (x == 32 && z == 24))
                continue;
            grid_data.tiles[z][x].region = lc1::RegionId{2};
            auto const corner = grid_data.origin + glm::vec2{x, z} * 16.0F;
            reference_data.blocks.push_back(
                {{corner.x, 0, corner.y}, {corner.x + 16, 8, corner.y + 16}});
        }
    }
    lc1::Continent const grid{std::move(grid_data)};
    lc1::Continent const reference{std::move(reference_data)};
    std::mt19937 random{41};
    std::uniform_real_distribution<float> x_position{-512, 512};
    std::uniform_real_distribution<float> z_position{-384, 384};
    std::uniform_real_distribution<float> travel{-1200, 1200};
    int sweeps = 0;
    for (int trial = 0; trial < 1600; ++trial) {
        glm::vec3 const start{x_position(random), 0, z_position(random)};
        float const half_width = trial % 3 == 0 ? 8.0F : 0.3F;
        bool const valid = lc1::WorldCollision{reference}.can_stand(start, half_width, 1.8F);
        check(lc1::WorldCollision{grid}.can_stand(start, half_width, 1.8F) == valid,
              "nearby tile selection agrees with full body overlap tests");
        if (!valid)
            continue;
        glm::vec2 const delta{trial % 5 == 0 ? 0.0F : travel(random), travel(random)};
        auto const expected = lc1::WorldCollision{reference}.move(start, delta, half_width, 1.8F);
        auto const actual = lc1::WorldCollision{grid}.move(start, delta, half_width, 1.8F);
        if (glm::distance(expected, actual) >= 0.001F)
            std::cerr << "trial " << trial << " start " << start.x << ',' << start.z << " delta "
                      << delta.x << ',' << delta.y << " half " << half_width << " expected "
                      << expected.x << ',' << expected.z << " actual " << actual.x << ','
                      << actual.z << '\n';
        check(glm::distance(expected, actual) < 0.001F,
              "local terrain candidates preserve long, diagonal and sliding sweeps");
        ++sweeps;
    }
    check(sweeps > 500, "exercise enough valid terrain sweeps");
}

void player_and_city()
{
    lc1::Continent const flat{flat_world()};
    lc1::Character straight{flat, {.position = flat.spawn()}, {}};
    lc1::Character diagonal{flat, {.position = flat.spawn()}, {}};
    straight.walk(0.1F, flat, {1, 0, 0}, false, true);
    diagonal.walk(0.1F, flat, {1, 0, 1}, false, true);
    check(near(glm::length(straight.position()), glm::length(diagonal.position())),
          "diagonal movement must not be faster");
    check(near(straight.position().y, 0) && near(straight.eye_position().y, 1.65F),
          "feet and camera remain at ground level");
    lc1::Character resumed{flat, {.position = flat.spawn()}, {}};
    resumed.walk(1.0F, flat, {1, 0, 0}, false, true);
    check(near(resumed.position().x, resumed.walk_speed()),
          "walking consumes the full elapsed time");

    lc1::Continent const city = lc1::Continent::make_present(fixtures);
    check(city.hills().empty() && city.tunnels().empty() && city.pilgrim_path().empty() &&
              city.rivers().empty() && !city.anchors().contains("MillWheel") &&
              !city.location(lc1::LocationId{41}) && !city.road(lc1::RoadId{40}),
          "the starter buildings do not install the demonstration mountain or mill loop");
    check(city.ground_height({30, 34}) == 0.F && city.ground_height({29, 65}) == 0.F &&
              lc1::WorldCollision{city}.can_stand({30, 0, 34}, .3F, 1.8F) &&
              lc1::WorldCollision{city}.can_stand({31, 0, 62}, .3F, 1.8F),
          "the former patrol house and stair tower leave open ground");
    lc1::Character player{city, {.position = city.spawn()}, {.base_walk_speed = 4.6F}};
    for (int frame = 0; frame < 600; ++frame)
        player.walk(1.0F / 60.0F, city, {0, 0, -1}, false, true);
    check(player.position().z < -10.0F, "WASD walk crosses the actual city gate");
    check(near(player.eye_position().y, 1.65F), "entering city does not change camera height");
    for (int frame = 0; frame < 600; ++frame)
        player.walk(1.0F / 60.0F, city, {0, 0, 1}, false, true);
    check(near(player.position().z, city.spawn().z), "the gate also allows exiting the city");
    auto const wall = lc1::WorldCollision{city}.move({40, 0, 32}, {0, -100}, 0.3F, 1.8F);
    check(near(wall.z, 0.3F), "city wall blocks movement beside the gate");

    std::mt19937 random{29};
    std::uniform_real_distribution<float> direction{-1.0F, 1.0F};
    for (int step = 0; step < 4000; ++step) {
        player.walk(0.1F, city, {direction(random), 0, direction(random)}, true, true);
        check(lc1::WorldCollision{city}.can_stand(player.position(), player.half_width(),
                                                  player.height()),
              "movement must preserve the nonpenetration invariant");
    }
}

void terrain_coverage()
{
    using namespace lc1;
    // A partial last row and column, both edges of a 32 km square and a small map.
    for (glm::ivec2 const metres :
         {glm::ivec2{36000, 24000}, glm::ivec2{32000, 32000}, glm::ivec2{768, 512}}) {
        auto const extent = (metres + 255) / 256;
        for (auto focus : {glm::ivec2{0}, extent / 2, extent - 1, glm::ivec2{extent.x - 1, 0}}) {
            auto nodes = terrain_lod(extent, focus);
            std::vector<int> cover(extent.x * extent.y);
            // Each interior edge segment must have an exact opposite at the neighbouring LOD.
            using Edge = std::array<int, 4>;
            std::map<Edge, int> seams;
            for (auto node : nodes) {
                auto const side = std::max(1, node.span);
                auto const start = glm::ivec2(node.x, node.z);
                auto const stop = glm::min(start + side, extent);
                for (int z = start.y; z < stop.y; ++z)
                    for (int x = start.x; x < stop.x; ++x) {
                        ++cover[z * extent.x + x];
                        if (glm::ivec2{x, z} == focus)
                            check(!node.span, "the observation point stays editable");
                    }
                glm::ivec2 const low = start * 256, high = glm::min(stop * 256, metres);
                auto edge = [&](glm::ivec2 a, glm::ivec2 b) {
                    if ((a.x == b.x && (a.x == 0 || a.x == metres.x)) ||
                        (a.y == b.y && (a.y == 0 || a.y == metres.y)))
                        return;
                    if (a.x > b.x || a.y > b.y)
                        --seams[{b.x, b.y, a.x, a.y}];
                    else
                        ++seams[{a.x, a.y, b.x, b.y}];
                };
                if (!node.span) {
                    // Editable terrain shares one metre samples with distant slopes.
                    for (int x = low.x; x < high.x; ++x) {
                        edge({x, high.y}, {x + 1, high.y});
                        edge({x + 1, low.y}, {x, low.y});
                    }
                    for (int z = low.y; z < high.y; ++z) {
                        edge({low.x, z}, {low.x, z + 1});
                        edge({high.x, z + 1}, {high.x, z});
                    }
                    continue;
                }
                auto grid = terrain_grid(node, {low, high}, 256);
                double area = 0;
                for (std::size_t i = 0; i < grid.indices.size(); i += 3) {
                    auto const a = grid.points.at(grid.indices.at(i));
                    auto const b = grid.points.at(grid.indices.at(i + 1));
                    auto const c = grid.points.at(grid.indices.at(i + 2));
                    float const twice = (b.y - a.y) * (c.x - a.x) - (b.x - a.x) * (c.y - a.y);
                    check(twice > 0, "all transition triangles face upwards");
                    area += twice / 2;
                    for (int j = 0; j < 3; ++j) {
                        auto const p = grid.points[grid.indices[i + j]],
                                   q = grid.points[grid.indices[i + (j + 1) % 3]];
                        if ((p.x == q.x && (p.x == low.x || p.x == high.x)) ||
                            (p.y == q.y && (p.y == low.y || p.y == high.y)))
                            edge(glm::ivec2(p), glm::ivec2(q));
                    }
                }
                check(area == (high.x - low.x) * (high.y - low.y),
                      "triangles cover the clipped node");
            }
            check(std::ranges::all_of(cover, [](int n) { return n == 1; }),
                  "cover every map chunk exactly once");
            check(std::ranges::all_of(seams, [](auto const &p) { return p.second == 0; }),
                  "no open edges between LODs");
        }
    }
}

void relief_across_chunks()
{
    using namespace lc1;
    auto data = flat_world();
    data.origin = {-512, -512};
    data.tiles.assign(64, std::vector<TileData>(64));
    data.spawn = {-500, 0, -500};
    data.hills = {{{-200, 0}, 96, 40, glm::vec2{330, 0}, 16}};
    data.rivers = {{{-100, 0}, {200, 0}, 4, 2, 0, {30, 30}}};
    Continent world{std::move(data)};
    for (float x : {-1.F, 0.F, 1.F, 199.F}) {
        check(world.exterior({x, 0})->height < 29, "a river crosses chunk boundaries on a ridge");
        check(near(world.exterior({x, -13})->height, 40.F),
              "both sides preserve the uncut plateau");
    }
    check(near(world.exterior({300, 0})->height, 40.F), "long hill reaches its final chunk");
}

void bell_ascent()
{
    using namespace lc1;
    auto const land = valley_fixture();
    auto const &route = land.pilgrim_path();
    check(!route.empty(), "a marked route connects the mill with the mountain shrine");
    WorldCollision collision{land};
    CharacterBody body;
    auto p = route.front();
    CharacterMotion motion{collision, body, p};
    for (int direction : {1, -1}) {
        for (std::size_t i = 1; i < route.size(); ++i) {
            auto const goal = route[direction > 0 ? i : route.size() - 1 - i];
            glm::vec3 delta{goal.x - p.x, 0, goal.z - p.z};
            int const steps = int(std::ceil(glm::length(delta) * 6));
            for (int k = 0; k < steps; ++k)
                motion.update(1.F / 60, collision, body, p, delta * (60.F / steps));
            check(glm::distance(p, goal) < .3F,
                  std::format("bell trail blocked near ({}, {}, {}), reached ({}, {}, {})", goal.x,
                              goal.y, goal.z, p.x, p.y, p.z));
        }
    }
}

void mill_walk()
{
    using namespace lc1;
    auto const land = valley_fixture();
    WorldCollision collision{land};
    CharacterBody body;
    for (int direction : {1, -1}) {
        glm::vec3 p = direction == 1 ? glm::vec3(0, 0, 0) : glm::vec3(0, 0, 112);
        CharacterMotion motion{collision, body, p};
        for (int i = 0; i < 3; ++i) {
            auto const *path =
                land.road(RoadId{static_cast<std::uint32_t>(direction == 1 ? 40 + i : 42 - i)});
            check(path != nullptr, "the falls walk connects the gate, pavilion, mill and village");
            for (std::size_t j = 1; j < path->points.size(); ++j) {
                auto goal = path->points[direction == 1 ? j : path->points.size() - 1 - j];
                glm::vec2 delta = goal - glm::vec2{p.x, p.z};
                int steps = static_cast<int>(std::ceil(glm::length(delta) * 10));
                auto v = glm::vec3{delta.x, 0, delta.y} * (60.F / steps);
                for (int k = 0; k < steps; k++) {
                    motion.update(1.F / 60, collision, body, p, v);
                    check(motion.on_ground() && p.y >= -.01F,
                          "the bridge and approaches support the walker above the channel");
                }
                check(glm::distance(goal, glm::vec2{p.x, p.z}) < .01F,
                      "both directions of the riverside route are unobstructed");
            }
        }
    }
}

void forest_trunks()
{
    using namespace lc1;
    auto data = flat_world();
    data.regions.front().type = RegionType::Forest;
    Continent const land{std::move(data)};
    WorldCollision collision{land};
    // Sample the visual grid, then query physics at the same root without a renderer.
    bool const found = visit_landscape(
        land, land.bounds(), land.bounds(), 1, false, [&](LandscapeSite const &tree, float) {
            auto const p = tree.base;
            auto const left = p - glm::vec3{2, 0, 0};
            auto const right = p + glm::vec3{2, 0, 0};
            if (!collision.can_stand(left, .3F, 1.8F) || !collision.can_stand(right, .3F, 1.8F))
                return false;
            check(!collision.can_stand(p, .3F, 1.8F), "the trunk occupies the rendered tree root");
            auto const end = collision.move(left, {4, 0}, .3F, 1.8F);
            check(end.x > left.x && end.x <= p.x - tree.radius() - .3F + .001F &&
                      collision.can_stand(end, .3F, 1.8F),
                  "a fast sweep stops at the trunk");
            auto const up = glm::vec3{0, 1.5F, 0};
            check(collision.segment_blocked(left + up, right + up, 0) &&
                      collision.camera_fraction(right + up, left + up, .2F) < 1,
                  "trunks block weapon and camera traces");
            check(!collision.segment_blocked(left + up * 10.F, right + up * 10.F, 0),
                  "a ray passes above the trunk");
            return true;
        });
    check(found, "forest fixture has an approachable tree");
}

lc1::ContinentData vegetation_world(lc1::RegionType habitat)
{
    auto data = flat_world();
    data.origin = {-128, -128};
    data.tiles = std::vector(16, std::vector<lc1::TileData>(16));
    data.regions.front().type = habitat;
    return data;
}

void vegetation_habitats()
{
    using namespace lc1;
    using enum RegionType;
    std::map<RegionType, std::set<TreeSpecies>> trees;
    std::map<RegionType, std::set<Understory>> plants;
    for (auto type : {Forest, Taiga, Archipelago, Tundra, Highlands, Wasteland, Plain}) {
        Continent const land{vegetation_world(type)};
        visit_forest(land, land.bounds(), [&](LandscapeSite const &site) {
            trees[type].insert(site.species);
            return false;
        });
        visit_understory(land, land.bounds(), [&](Understory kind, glm::vec3, float, float) {
            plants[type].insert(kind);
        });
        check(!trees[type].contains(TreeSpecies::Willow) &&
                  !plants[type].contains(Understory::Reed),
              "riverbank species stay out of dry terrain");
    }
    check(trees[Forest].contains(TreeSpecies::Oak) && trees[Forest].contains(TreeSpecies::Birch) &&
              plants[Forest].contains(Understory::Hazel) &&
              plants[Forest].contains(Understory::Fern),
          "temperate woodland mixes broadleaf trees with shrubs and ferns");
    check(trees[Taiga].contains(TreeSpecies::Spruce) && trees[Taiga].contains(TreeSpecies::Pine) &&
              !trees[Taiga].contains(TreeSpecies::Oak),
          "the northern forest has conifers in place of oak");
    check(trees[Archipelago].contains(TreeSpecies::Pine) &&
              !trees[Archipelago].contains(TreeSpecies::Oak) &&
              plants[Archipelago].contains(Understory::Broom) &&
              plants[Plain].contains(Understory::Broom),
          "coastal pine stands and open plains have broom");
    check(plants[Wasteland].contains(Understory::Sage) &&
              !plants[Wasteland].contains(Understory::Fern),
          "dry ground supports sage and excludes woodland ferns");
    check(plants[Tundra].contains(Understory::Juniper) &&
              plants[Highlands].contains(Understory::Juniper),
          "hardy juniper grows in the tundra and highlands");
}

void vegetation_clearance()
{
    using namespace lc1;
    auto data = vegetation_world(RegionType::Forest);
    data.rivers = {{{48, -128}, {48, 128}, 6, 1}};
    for (auto &row : data.tiles) {
        row.front().region = RegionId{2};
        row[2].water_depth = 1;
    }
    data.locations = {{LocationId{1},
                       "North",
                       LocationType::Village,
                       RegionId{1},
                       {{-40, -112}, {-24, -96}},
                       {-32, -104}},
                      {LocationId{2},
                       "South",
                       LocationType::Village,
                       RegionId{1},
                       {{-40, 96}, {-24, 112}},
                       {-32, 104}}};
    data.roads = {
        {RoadId{1}, "Forest road", LocationId{1}, LocationId{2}, 8, {{-32, -104}, {-32, 104}}}};
    Continent const land{std::move(data)};
    auto clear = [&](glm::vec3 root) {
        glm::vec2 const p{root.x, root.z};
        check(!land.road_at(p) && !land.location_at(p),
              "vegetation leaves roads and villages clear");
        check(land.ground_height(p).value_or(-1) >= 0 && land.geography(p).y == 0,
              "vegetation stays out of the sea, river channel and flooded tiles");
    };
    bool river_willow = false, river_reed = false, lake_willow = false, lake_reed = false;
    visit_forest(land, land.bounds(), [&](LandscapeSite const &site) {
        clear(site.root());
        if (site.species == TreeSpecies::Willow)
            (site.base.x > 0 ? river_willow : lake_willow) = true;
        return false;
    });
    visit_understory(land, land.bounds(), [&](Understory kind, glm::vec3 root, float, float) {
        clear(root);
        if (kind == Understory::Reed)
            (root.x > 0 ? river_reed : lake_reed) = true;
    });
    check(river_willow && river_reed, "a river supports willows and reeds on its banks");
    check(lake_willow && lake_reed, "a flooded area supports willows and reeds along its shore");
}

void vegetation_reload()
{
    using namespace lc1;
    auto sample = [](bool streamed) {
        Continent const land{vegetation_world(RegionType::Forest)};
        auto const bounds = land.bounds();
        std::multiset<std::tuple<TreeSpecies, float, float, float, float, float>> trees;
        std::multiset<std::tuple<Understory, float, float, float, float, float>> plants;
        auto tree = [&](LandscapeSite const &site) {
            auto const p = site.root();
            trees.emplace(site.species, p.x, p.y, p.z, site.a, site.scale);
            return false;
        };
        auto plant = [&](Understory kind, glm::vec3 p, float yaw, float scale) {
            plants.emplace(kind, p.x, p.y, p.z, yaw, scale);
        };
        if (streamed) {
            visit_landscape(land, bounds, bounds, 1, false, [&](LandscapeSite const &site, float) {
                if (site.kind == LandscapeSite::Kind::Tree)
                    tree(site);
                return false;
            });
            visit_understory(land, {{17, bounds.min.y}, bounds.max}, plant);
            visit_understory(land, {bounds.min, {17, bounds.max.y}}, plant);
        }
        else {
            visit_forest(land, bounds, tree);
            visit_understory(land, bounds, plant);
        }
        check(!trees.empty() && !plants.empty(), "the forest has both trees and understory");
        return std::pair{std::move(trees), std::move(plants)};
    };
    check(sample(false) == sample(true),
          "streaming in separate pages preserves vegetation species and transforms");
}

void present_relief()
{
    auto const world = lc1::Continent::make_present();
    using enum lc1::RegionType;
    std::set<lc1::RegionType> biomes;
    bool summit = false;
    auto const origin = world.bounds().min;
    for (std::size_t row = 0; row < world.rows(); ++row) {
        for (std::size_t column = 0; column < world.columns(); ++column) {
            auto const point = origin + glm::vec2{column, row} * world.tile_size();
            auto const *region = world.region_at(point);
            biomes.insert(region->type);
            if (!summit && region->type == Highlands && point.y < world.spawn().z &&
                region->walkable() && world.ground_height(point).value_or(0.F) > 180.F)
                summit = true;
        }
    }
    for (auto type : {Plain, Forest, Wasteland, Highlands, Taiga, Tundra, Archipelago, Sea})
        check(biomes.contains(type), "present map includes all seven land biomes and the sea");
    check(summit, "the northern range has a physical summit rather than a blocked tile");
}

void valley_relief()
{
    auto const world = valley_fixture();
    auto const plateau = world.exterior({-340, 204});
    auto const valley = world.exterior({-340, 117});
    auto const ridge = world.exterior({-340, 10});
    check(plateau && valley && ridge && plateau->height > valley->height &&
              ridge->height > valley->height && near(plateau->normal.y, 1.F),
          "a flat western shelf and the opposite ridge enclose a lower valley");
    auto const hill = world.exterior({96.0F, 32.0F});
    check(hill && hill->height > 9.5F, "present scene contains a substantial terrain hill");
    check(hill->normal.y < 0.999F, "terrain hill has a non-flat surface normal");
    auto const spawn_height = world.ground_height({world.spawn().x, world.spawn().z});
    check(spawn_height && near(*spawn_height, 0.0F), "spawn remains on flat traversable ground");
    auto const showcase_edge = world.exterior({22.0F, 32.0F});
    check(showcase_edge && near(showcase_edge->height, 0.0F),
          "terrain relief does not intrude into the PBR showcase footprint");

    auto const approach = world.ground_height({70.0F, 32.0F});
    check(approach.has_value(), "hill approach is walkable");
    lc1::Character walker{world, {.position = {70.0F, *approach, 32.0F}}, {}};
    for (int frame = 0; frame < 500; ++frame) {
        walker.walk(1.0F / 60.0F, world, {1.0F, 0.0F, 0.0F}, false, true);
        apply_character_intent(walker, 1.0F / 60.0F, world, {});
    }
    check(walker.on_ground() && walker.position().y > 2.0F,
          "character climbs the fixture relief instead of staying at Y=0");
    auto const ground = world.ground_height({walker.position().x, walker.position().z});
    check(ground && std::abs(walker.position().y - *ground) < 0.01F,
          "character feet follow the sampled terrain height");

    float const takeoff_height = walker.position().y;
    walker.request_jump();
    for (int frame = 0; frame < 300; ++frame)
        apply_character_intent(walker, 1.0F / 60.0F, world, {});
    check(walker.on_ground() && walker.position().y > takeoff_height - 1.0F,
          "jumping on a terrain slope lands back on the hill instead of falling through");

    // Match the game loop order: vertical update first, then controller-driven
    // horizontal movement. A walking/running jump must not outrun the support query.
    for (bool running : {false, true}) {
        auto const start = world.ground_height({78.0F, 32.0F});
        check(start.has_value(), "slope jump start is grounded");
        lc1::Character slope_jumper{world, {.position = {78.0F, *start, 32.0F}}, {}};
        slope_jumper.request_jump();
        for (int frame = 0; frame < 600; ++frame) {
            apply_character_intent(slope_jumper, 1.0F / 60.0F, world, {});
            slope_jumper.walk(1.0F / 60.0F, world, {1.0F, 0.0F, 0.0F}, running, true);
        }
        apply_character_intent(slope_jumper, 1.0F / 60.0F, world, {});
        auto const landed_ground =
            world.ground_height({slope_jumper.position().x, slope_jumper.position().z});
        check(landed_ground && slope_jumper.on_ground() &&
                  std::abs(slope_jumper.position().y - *landed_ground) < 0.01F,
              "a moving jump on a hill lands on terrain rather than falling through");
    }
}

void continental_watersheds()
{
    using namespace lc1;
    auto const world = Continent::make_present();
    // The southwest transect is defined in docs/technical-design/map/geography.md.
    // Map coordinates use 15 metres per SVG unit, independent of the terrain grid.
    auto const map_point = [&](float x, float y) {
        return world.bounds().min + glm::vec2{x, y} * 15.F;
    };
    auto const height = [&](float x, float y) {
        return world.exterior(map_point(x, y)).value().height;
    };
    auto const summit = height(960, 1190);
    auto const shoulder = height(985, 1265);
    auto const coast = height(1080, 1350);
    check(summit > 180 && summit > shoulder && shoulder > 50 && coast < 25 &&
              world.ground_height(map_point(1080, 1350)).has_value(),
          "the southwest spine descends through foothills to a walkable coastal plain");
    // Inland lakes and the shared river junction in map/tectonics.json.
    for (auto p : {map_point(1420, 232), map_point(1716, 776), map_point(1036, 862)}) {
        check(world.geography(p).y > 0 && world.ground_height(p).has_value(),
              "both lakes and the main confluence are inland water");
    }
    auto const p = map_point(1080, 1350);
    auto const ground = WorldCollision{world}.support_below({p.x, coast + 1, p.y}, 2);
    check(coast > 0 && ground && std::abs(ground->height - coast) < .05F,
          "terrain collision follows the atlas away from authored ridges");
    for (float west : {650.F, 1250.F}) {
        bool outlet = false;
        for (float y = 125; y < 290 && !outlet; ++y)
            for (float x = west; x < west + 350 && !outlet; ++x)
                if (world.tile_at(map_point(x, y))->water_depth > 0)
                    for (auto delta :
                         {glm::vec2{1, 0}, glm::vec2{-1, 0}, glm::vec2{0, -1}, glm::vec2{0, 1}})
                        outlet |=
                            world.region_at(map_point(x, y) + delta * world.tile_size())->type ==
                            RegionType::Sea;
        check(outlet, "each side of the north bay has streams reaching the sea");
    }
}

void showcase_platform_jump()
{
    auto const continent =
        lc1::demo::make_continent({"present", lc1::present_continent_version}, fixtures);
    check(lc1::WorldCollision{continent}.can_stand(continent.spawn(), 0.3F, 1.8F),
          "relocated showcase leaves the spawn clear");
    auto const exhibit_origin =
        continent.spawn() + lc1::demo::showcase_offset(continent.identity());
    check(!lc1::WorldCollision{continent}.can_stand(exhibit_origin + glm::vec3{13.5F, 0, 16}, 0.3F,
                                                    1.8F),
          "showcase collision moves with the exhibit");
    auto const blocks = lc1::demo::showcase_blocks();
    // The unshifted plinths overlap the riverside path on the present map.
    // Exercise the two ledge heights on the same flat ground.
    auto floor = flat_world();
    floor.origin.y = 0;
    floor.spawn.z = 32;
    lc1::Continent const world{floor, blocks};

    // The east front plinth is x in [6, 21], z in [14, 18], top at y=0.8.
    lc1::Character character{world, {.position = {13.5F, 0.0F, 18.8F}}, {}};
    character.request_jump();
    bool reached_plinth = false;
    for (int frame = 0; frame < 180; ++frame) {
        apply_character_intent(character, 1.0F / 60.0F, world, {});
        if (character.on_ground() && character.position().y > 0.7F) {
            reached_plinth = true;
            break;
        }
        if (character.position().z > 17.0F)
            character.walk(1.0F / 60.0F, world, {0.0F, 0.0F, -1.0F}, false, true);
    }
    check(!reached_plinth && character.on_ground() && std::abs(character.position().y) < 0.01F &&
              character.position().z > 18.0F,
          "a half-meter jump cannot climb a 0.8-meter showcase plinth");

    // A 0.4-meter ledge exceeds step height but remains within jump reach.
    auto low_blocks = blocks;
    for (auto &block : low_blocks) {
        if (block.min.x == 6.0F && block.min.z == -18.0F && block.max.y == 0.8F)
            block.max.y = 0.4F;
    }
    lc1::Continent const low_world{floor, low_blocks};
    lc1::Character low_jumper{low_world, {.position = {13.5F, 0.0F, 18.8F}}, {}};
    low_jumper.request_jump();
    bool reached_low_plinth = false;
    for (int frame = 0; frame < 180; ++frame) {
        apply_character_intent(low_jumper, 1.0F / 60.0F, low_world, {});
        if (low_jumper.on_ground() && std::abs(low_jumper.position().y - 0.4F) < 0.01F) {
            reached_low_plinth = true;
            break;
        }
        if (low_jumper.position().z > 17.0F)
            low_jumper.walk(1.0F / 60.0F, low_world, {0.0F, 0.0F, -1.0F}, true, true);
    }
    check(reached_low_plinth, "a half-meter jump lands on a reachable walkable ledge");

    // Start on top to verify walking and jumping down independently of jump reach.
    lc1::Character descending{world, {.position = {13.5F, 0.8F, 16.0F}}, {}};
    check(descending.position().x > 6.0F && descending.position().x < 21.0F &&
              descending.position().z > 14.0F && descending.position().z < 18.0F,
          "showcase plinth landing stays within the platform footprint");

    // Moving on the plinth must not treat the solid block underneath as an invalid start.
    descending.walk(1.0F / 60.0F, world, {1.0F, 0.0F, 0.0F}, false, true);
    apply_character_intent(descending, 1.0F / 60.0F, world, {});
    check(descending.on_ground() && descending.position().y > 0.7F,
          "walking on a showcase plinth remains valid");

    // Walk and jump off the east edge. The foot support must persist until the body
    // footprint has cleared the plinth, otherwise the falling body clips its side and
    // the next horizontal move starts from an invalid position.
    descending.request_jump();
    bool reached_ground = false;
    for (int frame = 0; frame < 300; ++frame) {
        apply_character_intent(descending, 1.0F / 60.0F, world, {});
        descending.walk(1.0F / 60.0F, world, {1.0F, 0.0F, 0.0F}, true, true);
        if (descending.on_ground() && descending.position().y < 0.1F) {
            reached_ground = true;
            break;
        }
    }
    check(reached_ground, "jumping down from a showcase plinth lands on the ground");
}

void scenario_blocks()
{
    using namespace lc1;
    ContinentBlock const platform{.min = {12, 0, 10}, .max = {16, 4, 14}, .walkable_top = true};
    ContinentBlock const ornament{.min = {18, 1, 10},
                                  .max = {19, 3, 11},
                                  .surface = ContinentSurface::Wood,
                                  .solid = false,
                                  .shape = BlockShape::CylinderY};
    std::array const blocks{platform, ornament};
    for (auto const &map : {ContinentIdentity{"prototype", 1},
                            ContinentIdentity{"present", present_continent_version}}) {
        auto const continent = Continent::load(map, fixtures, blocks);
        auto const &placed = continent.blocks().back();
        check(placed.min == continent.spawn() + ornament.min &&
                  placed.max == continent.spawn() + ornament.max && !placed.solid &&
                  placed.surface == ornament.surface && placed.shape == ornament.shape,
              "scenario blocks keep their shape and material when placed relative to spawn");
        auto const feet = continent.spawn() + glm::vec3{14, 4.25F, 12};
        auto const support = WorldCollision{continent}.support_below(feet, 0.3F);
        check(support && near(support->height, continent.spawn().y + platform.max.y),
              "a character can land on the authored platform on either continent");
    }
}

void switchback_stairs()
{
    lc1::Continent const world = lc1::Continent::make_prototype();

    // The southwest corner has open ground plus both stacked landings at one XZ.
    auto const ground_level = lc1::WorldCollision{world}.support_below({29.0F, 0.5F, 65.0F}, 0.6F);
    auto const middle_level = lc1::WorldCollision{world}.support_below({29.0F, 10.5F, 65.0F}, 1.0F);
    auto const top_level = lc1::WorldCollision{world}.support_below({29.0F, 20.0F, 65.0F}, 1.0F);
    check(ground_level && std::abs(ground_level->height) < 0.01F,
          "spiral stair has a ground level at the southwest corner");
    check(middle_level && std::abs(middle_level->height - 9.6F) < 0.01F,
          "spiral stair has a middle landing at the same XZ");
    check(top_level && std::abs(top_level->height - 19.2F) < 0.01F,
          "spiral stair has a top landing at the same XZ");

    // Flights from the two loops are also stacked above one another.
    auto const lower_flight = lc1::WorldCollision{world}.support_below({29.0F, 1.5F, 62.1F}, 1.0F);
    auto const upper_flight = lc1::WorldCollision{world}.support_below({29.0F, 11.0F, 62.1F}, 1.0F);
    check(lower_flight && std::abs(lower_flight->height - 1.2F) < 0.01F,
          "lower spiral flight is a walkable surface");
    check(upper_flight && std::abs(upper_flight->height - 10.8F) < 0.01F,
          "upper spiral flight is another walkable surface at the same XZ");

    lc1::Character character{world, {.position = {29.0F, 0.0F, 65.2F}}, {}};
    auto step_towards = [&](glm::vec3 direction, auto stop) {
        for (int frame = 0; frame < 1600; ++frame) {
            apply_character_intent(character, 1.0F / 60.0F, world, {});
            character.walk(1.0F / 60.0F, world, direction, false, true);
            if (stop(character.position()))
                break;
        }
    };
    auto check_level = [&](float height, std::string_view message) {
        check(character.on_ground() && std::abs(character.position().y - height) < 0.01F, message);
    };

    step_towards({0.0F, 0.0F, -1.0F},
                 [](glm::vec3 const &position) { return position.z <= 59.2F; });
    check_level(2.4F, "first flight reaches the 2.4 m northwest landing");

    step_towards({1.0F, 0.0F, 0.0F}, [](glm::vec3 const &position) { return position.x >= 35.0F; });
    check_level(4.8F, "second flight reaches the 4.8 m northeast landing");

    step_towards({0.0F, 0.0F, 1.0F}, [](glm::vec3 const &position) { return position.z >= 65.0F; });
    check_level(7.2F, "third flight reaches the 7.2 m southeast landing");

    step_towards({-1.0F, 0.0F, 0.0F},
                 [](glm::vec3 const &position) { return position.x <= 29.0F; });
    check_level(9.6F, "fourth flight completes the 9.6 m lower loop");

    step_towards({0.0F, 0.0F, -1.0F},
                 [](glm::vec3 const &position) { return position.z <= 59.2F; });
    check_level(12.0F, "fifth flight climbs above the lower loop");

    step_towards({1.0F, 0.0F, 0.0F}, [](glm::vec3 const &position) { return position.x >= 35.0F; });
    check_level(14.4F, "sixth flight reaches the 14.4 m northeast landing");

    step_towards({0.0F, 0.0F, 1.0F}, [](glm::vec3 const &position) { return position.z >= 65.0F; });
    check_level(16.8F, "seventh flight reaches the 16.8 m southeast landing");

    step_towards({-1.0F, 0.0F, 0.0F},
                 [](glm::vec3 const &position) { return position.x <= 29.0F; });
    check_level(19.2F, "eighth flight completes the 19.2 m upper loop");
}

void camera_projection()
{
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 0, 10});
    camera.look_at({0, 0, 0});
    camera.set_zfar(200.0F);
    camera.set_aspect_ratio(2.0F);
    camera.set_fov_y(90.0F);
    auto project = [&](glm::vec3 point) {
        glm::vec4 const clip = camera.view_projection_matrix() * glm::vec4{point, 1.0F};
        return glm::vec3{clip} / clip.w;
    };
    check(near(project({20, 10, 0}).x, 1.0F) && near(project({20, 10, 0}).y, 1.0F),
          "perspective field of view respects aspect ratio without a second Y flip");
    check(near(project({5, 0, 0}).x, 0.25F) && near(project({5, 0, -10}).x, 0.125F),
          "doubling depth halves the apparent size");
    check(near(project({0, 0, 9.9F}).z, 0.0F) && near(project({0, 0, -190}).z, 1.0F),
          "perspective depth maps the near/far planes to Vulkan's zero-to-one range");
}

void perspective_camera_zoom()
{
    glm::vec3 const player{0, 0, 0};
    lc1::scene::FpsCamera camera;
    camera.set_zfar(800.0F);
    lc1::ObliqueCameraController controller{player};
    controller.apply(camera);
    auto project = [&](glm::vec3 point) {
        glm::vec4 const clip = camera.view_projection_matrix() * glm::vec4{point, 1.0F};
        return glm::vec3{clip} / clip.w;
    };
    auto const center = controller.center();
    auto const forward = camera.forward();
    auto const sample = center + camera.right() * 5.0F;
    float const initial_size = project(sample).x;
    float const initial_distance = glm::distance(camera.position(), center);
    check(initial_size > project(sample + forward * 20.0F).x,
          "the active oblique map camera has perspective foreshortening");

    controller.zoom(1.0F);
    auto const first_target = controller.view_height();
    auto settled = controller;
    auto settled_camera = camera;
    for (int frame = 0; frame < 600; ++frame)
        settled.update(1.0F / 60.0F, settled_camera, player);
    float const target_distance = glm::distance(settled_camera.position(), center);
    controller.apply(camera);
    check(near(glm::distance(camera.position(), center), initial_distance),
          "wheel input changes the target without snapping the camera");
    controller.update(0.0F, camera, player);
    check(near(glm::distance(camera.position(), center), initial_distance),
          "zero elapsed time does not advance zoom smoothing");
    controller.update(1.0F / 60.0F, camera, player);
    float const partial_distance = glm::distance(camera.position(), center);
    check(partial_distance < initial_distance && partial_distance > target_distance,
          "zoom moves partway toward its target like recenter smoothing");
    controller.update(1.0F / 60.0F, camera, player);
    check(glm::distance(camera.position(), center) < partial_distance,
          "zoom keeps settling after wheel input ends");
    controller.zoom(1.0F);
    check(controller.view_height() < first_target,
          "successive wheel events accumulate on the target framing");
    controller.zoom(-1.0F);
    controller.update(0.1F, camera, player);
    check(glm::distance(camera.position(), center) < initial_distance &&
              project(sample).x > initial_size,
          "wheel zoom approaches the target and increases apparent size");
    check(glm::length(project(center) * glm::vec3{1, 1, 0}) < 0.001F &&
              glm::length(camera.forward() - forward) < 0.001F,
          "zoom preserves the target at screen center and the fixed viewing angle");
    controller.zoom(-1.0F);
    controller.update(0.1F, camera, player);
    check(near(glm::distance(camera.position(), center), initial_distance),
          "reverse wheel input restores the camera distance");

    controller.zoom(20.0F);
    controller.update(0.1F, camera, player);
    check(project(center).z > 0.0F && project(center).z < 1.0F && camera.position().y > player.y,
          "large zoom input keeps the target visible and camera above the ground");

    controller.set_height_limits(30.0F, 40.0F);
    controller.apply(camera);
    check(near(camera.position().y - center.y, 30.0F),
          "setting the range immediately clamps the displayed camera height");
    controller.zoom(-100.0F);
    controller.update(0.1F, camera, player);
    check(near(camera.position().y - center.y, 40.0F),
          "zooming out respects the configured maximum height");
    controller.zoom(100.0F);
    controller.update(0.1F, camera, player);
    check(near(camera.position().y - center.y, 30.0F),
          "zooming in respects the configured minimum height");
}

void camera_lock_and_edge_pan()
{
    lc1::GroundBounds const bounds{{-100, -100}, {100, 100}};
    glm::vec3 const player{0, 0, 0};
    lc1::scene::FpsCamera camera;
    lc1::ObliqueCameraController controller{player};
    auto same = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 0.001F; };
    controller.pan(0.1F, {-1, 0}, bounds);
    controller.update(0.1F, camera, {3, 0, 4});
    check(controller.locked() && same(controller.center(), {3, 0.9F, 4}),
          "locked camera follows the player and ignores pan");
    auto const before_unlock = controller.center();
    controller.toggle_lock();
    controller.update(0.1F, camera, {10, 0, 10});
    check(!controller.locked() && same(controller.center(), before_unlock),
          "unlocking preserves the center instead of following movement");
    controller.pan(0.1F, {-1, 0}, bounds);
    controller.update(0.1F, camera, player);
    auto const pan = controller.center() - before_unlock;
    check(glm::dot(pan, camera.right()) < -1 && std::abs(glm::dot(pan, camera.heading())) < 0.001F,
          "pan follows the fixed camera basis");
    controller.recenter({10, 0, 10});
    controller.update(0.1F, camera, {10, 0, 10});
    check(!controller.locked() && same(controller.center(), {10, 0.9F, 10}),
          "recenter does not change the follow lock");
    controller.update(0.1F, camera, {12, 0, 10});
    check(same(controller.center(), {10, 0.9F, 10}), "recenter does not enable later following");
    controller.toggle_lock();
    controller.update(0.1F, camera, {12, 0, 10});
    check(controller.locked() && same(controller.center(), {12, 0.9F, 10}),
          "locking again immediately follows the player");
    lc1::ObliqueCameraController side{player};
    lc1::ObliqueCameraController corner{player};
    side.toggle_lock();
    corner.toggle_lock();
    auto const start = side.center();
    side.pan(0.1F, {-1, 0}, bounds);
    corner.pan(0.1F, {-1, 1}, bounds);
    check(near(glm::length(side.center() - start), glm::length(corner.center() - start)),
          "corner pan does not exceed the maximum side speed");
    for (int frame = 0; frame < 100; ++frame)
        corner.pan(0.1F, {-1, 1}, {{-2, -2}, {2, 2}});
    check(std::abs(corner.center().x) <= 2 && std::abs(corner.center().z) <= 2,
          "free camera center stays within the continent");
}

} // namespace tests
