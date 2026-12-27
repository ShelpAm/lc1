#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/physics/hitbox.hpp"

#include "../terrain/surface.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/physics/character-motion.hpp"
#include "lc1/game/terrain/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace lc1 {
std::optional<float> Hitbox::intersect(glm::vec3 from, glm::vec3 to, float radius) const
{
    auto const half = extent + glm::vec3{radius};
    if (yaw == 0)
        return segment_box_fraction(from, to, center - half, center + half);
    auto angle = glm::radians(yaw);
    auto c = std::cos(angle), s = std::sin(angle);
    auto local = [&](glm::vec3 p) {
        p -= center;
        return glm::vec3{c * p.x - s * p.z, p.y, s * p.x + c * p.z};
    };
    return segment_box_fraction(local(from), local(to), -half, half);
}

namespace {

GroundBounds segment_area(glm::vec3 from, glm::vec3 to, float radius)
{
    glm::vec2 const a{from.x, from.z}, b{to.x, to.z};
    return {glm::min(a, b) - radius, glm::max(a, b) + radius};
}

// The tile index covers a square. Enclose both endpoints and the query radius,
// including the longer half if rounding puts the midpoint off centre.
std::span<std::size_t const> segment_candidates(Continent const &continent, GroundBounds area)
{
    auto const center = (area.min + area.max) * .5F;
    auto const half = glm::max(area.max - center, center - area.min);
    auto const radius = std::max(half.x, half.y);
    auto const candidates = continent.collision_candidates(center, radius);
    // Longer shots often fit in one chunk even when they span several tiles.
    // Its list also includes decoration, so use it only when it is smaller.
    if (radius > continent.tile_size() * .5F) {
        auto const &chunk = continent.chunk_at(area.min);
        if (chunk.blocks.size() < candidates.size() && &chunk == &continent.chunk_at(area.max))
            return chunk.blocks;
    }
    return candidates;
}

// A sweep may include fresh candidates before the first successful cut is published.
bool replaced(Terrain const &terrain, std::span<Tree const> trees, glm::vec3 p)
{
    return terrain.managed_tree(p) || std::ranges::any_of(trees, [&](Tree const &t) {
               return t.definition.landscape.value() && t.position().x == p.x &&
                      t.position().z == p.z;
           });
}

bool removed(ContinentBlock const &block, Terrain const &terrain, std::span<Tree const> trees)
{
    return terrain.collapsed(block.building) ||
           ((block.shape == BlockShape::TreeTrunk || block.shape == BlockShape::TreeCrown) &&
            replaced(terrain, trees, trunk_position(block)));
}

template <class Predicate>
bool any_environment_box(Continent const &continent, Terrain const &terrain,
                         std::span<Tree const> trees, std::span<OreNode const> ores,
                         GroundBounds query, Predicate predicate, std::uint32_t ignored_tree = 0,
                         std::uint32_t ignored_ore = 0)
{
    for (auto const &box : terrain.structures())
        if (box.max.x >= query.min.x && box.min.x <= query.max.x && box.max.z >= query.min.y &&
            box.min.z <= query.max.y && predicate(box.min, box.max))
            return true;
    for (auto const &tree : trees) {
        if (tree.keyid == ignored_tree)
            continue;
        // A detached log can move independently of its trunk. Only reject whole
        // standing trees before materialising their collision boxes.
        auto const &p = tree.instance.position;
        auto const radius = tree.definition.trunk_radius;
        if (!tree.fallen() && (p[0] + radius < query.min.x || p[0] - radius > query.max.x ||
                               p[2] + radius < query.min.y || p[2] - radius > query.max.y))
            continue;
        for (auto const &box : tree.collision_boxes())
            if (predicate(box.min, box.max))
                return true;
    }
    for (auto const &ore : ores)
        if (ore.keyid != ignored_ore) {
            auto const size = ore.size();
            auto const low = ore.position() - glm::vec3{size.x / 2, 0, size.z / 2};
            if (predicate(low, low + size))
                return true;
        }
    return visit_forest(continent, query, [&](LandscapeSite const &site) {
        if (replaced(terrain, trees, site.root()))
            return false;
        float const r = site.radius();
        return predicate(site.root() - glm::vec3{r, 0, r},
                         site.root() + glm::vec3{r, 8.F * site.scale, r});
    });
}

bool finite(glm::vec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool overlaps(glm::vec2 position, glm::vec2 half_width, GroundBounds obstacle)
{
    return position.x + half_width.x > obstacle.min.x &&
           position.x - half_width.x < obstacle.max.x &&
           position.y + half_width.y > obstacle.min.y && position.y - half_width.y < obstacle.max.y;
}

// Continuous separating-axis test: intersect the time intervals in which the
// moving box projects onto the triangle on each of the 13 candidate axes.
struct TerrainHit {
    float time;
    float height;
    glm::vec3 normal;
};

std::optional<TerrainHit> terrain_sweep(TerrainSurface const &surface, glm::vec3 start,
                                        glm::vec3 delta, glm::vec3 radius, bool body = false,
                                        TerrainSweepCache *cache = nullptr)
{
    auto const &continent = surface.continent;
    auto const &terrain = surface.terrain;
    auto low = glm::min(start, start + delta) - radius;
    auto high = glm::max(start, start + delta) + radius;
    // The unmodified half-space has an exact, constant-time box sweep.
    bool const has_detail =
        terrain.overlaps(low, high) ||
        continent.touches_elevation({glm::vec2(low.x, low.z) - Terrain::spacing,
                                     glm::vec2(high.x, high.z) + Terrain::spacing}) ||
        continent.touches_trail({{low.x, low.z}, {high.x, high.z}}) ||
        continent.touches_river({glm::vec2(low.x, low.z) - Terrain::spacing,
                                 glm::vec2(high.x, high.z) + Terrain::spacing});
    if (!has_detail) {
        float max_grade = 0;
        // The sampled cells reach one lattice interval past the swept body.
        // Short sweeps normally stay within one indexed chunk.
        auto const &chunk = continent.chunk_at(glm::vec2(low.x, low.z) - Terrain::spacing);
        bool const local =
            &chunk == &continent.chunk_at(glm::vec2(high.x, high.z) + Terrain::spacing);
        auto const hills = continent.hills();
        auto const count = local ? chunk.hills.size() : hills.size();
        for (std::size_t i = 0; i < count; ++i) {
            auto const &hill = hills[local ? chunk.hills[i] : i];
            if (hill.end) {
                auto const margin = hill.radius + Terrain::spacing;
                if (low.x > std::max(hill.center.x, hill.end->x) + margin ||
                    high.x < std::min(hill.center.x, hill.end->x) - margin ||
                    low.z > std::max(hill.center.y, hill.end->y) + margin ||
                    high.z < std::min(hill.center.y, hill.end->y) - margin)
                    continue;
                auto const axis = *hill.end - hill.center;
                auto const midpoint = glm::vec2{low.x + high.x, low.z + high.z} * 0.5F;
                auto offset = midpoint - hill.center;
                float const length2 = glm::dot(axis, axis);
                if (length2 > 0)
                    offset -= axis * glm::clamp(glm::dot(offset, axis) / length2, 0.F, 1.F);
                if (glm::length(offset) >
                    margin + 0.5F * glm::length(glm::vec2{high.x - low.x, high.z - low.z}))
                    continue;
                // The smooth profile bound does not apply to carved gullies.
                max_grade = std::max(
                    max_grade,
                    hill.ruggedness > 0 ? 1.F : 1.5F * hill.peak / (hill.radius - hill.crest));
                continue;
            }
            auto const closest = glm::clamp(hill.center, glm::vec2(low.x, low.z) - Terrain::spacing,
                                            glm::vec2(high.x, high.z) + Terrain::spacing);
            float const falloff = 1 - glm::distance(closest, hill.center) / hill.radius;
            if (falloff > 0)
                max_grade = std::max(max_grade, 2 * hill.peak * falloff / hill.radius);
        }
        bool const tunnel = std::ranges::any_of(continent.tunnels(), [&](TerrainTunnel const &t) {
            auto const margin = t.radius + Terrain::tunnel_blend + Terrain::spacing;
            return glm::all(glm::lessThanEqual(low, glm::max(t.from, t.to) + margin)) &&
                   glm::all(glm::greaterThanEqual(high, glm::min(t.from, t.to) - margin));
        });
        if (max_grade == 0 && !tunnel) {
            if (delta.y < 0 && low.y <= 0 && start.y >= radius.y)
                return TerrainHit{(radius.y - start.y) / delta.y, 0, {0, 1, 0}};
            return std::nullopt;
        }
        // The profile slope bounds both horizontal derivatives. Below
        // this grade even their combined slope only contributes foot support.
        if (!tunnel && max_grade < 0.42F) {
            if (body || (delta.y > 0 && delta.x == 0 && delta.z == 0))
                return std::nullopt;
            if (radius.y == 0 && delta.x == 0 && delta.z == 0) {
                low.x = high.x = start.x;
                low.z = high.z = start.z;
            }
        }
    }
    if (glm::length(delta) > 4.F) {
        int const pieces = static_cast<int>(std::ceil(glm::length(delta) / 4.F));
        float const scale = 1.F / static_cast<float>(pieces);
        for (int i = 0; i < pieces; ++i) {
            float const begin = static_cast<float>(i) * scale;
            if (auto hit =
                    terrain_sweep(surface, start + begin * delta, delta * scale, radius, body)) {
                hit->time = begin + scale * hit->time;
                return hit;
            }
        }
        return std::nullopt;
    }
    auto const first = glm::ivec3(glm::ceil(low / Terrain::spacing)) - 1;
    auto const last = glm::ivec3(glm::floor(high / Terrain::spacing)) + 1;
    // A flat triangle can end at a cut. In edited cells the rim must
    // support the entire footprint even if its centre is over empty space.
    bool const vertical = radius.y == 0 && delta.x == 0 && delta.z == 0;
    bool const follow_center = vertical && delta.y < 0 && (!has_detail || radius.x == 0);
    std::optional<TerrainHit> best;
    TerrainSweepCache temporary;
    auto &mesh = cache ? *cache : temporary;
    if (first != mesh.first || last != mesh.last) {
        mesh.first = first;
        mesh.last = last;
        mesh.triangles = surface.cells(first, last);
        if (body)
            std::erase_if(mesh.triangles, [](auto const &t) {
                auto const normal = glm::cross(t.b - t.a, t.c - t.a);
                return normal.y > 0.65F * glm::length(normal);
            });
    }
    for (auto const &[a, b, c] : mesh.triangles) {
        auto const normal = glm::cross(b - a, c - a);
        if (!body && glm::dot(normal, delta) > 0)
            continue;
        // Walkable inclines follow the centre of the feet. Side contacts use the full box.
        if (follow_center && normal.y > 0.85F * glm::length(normal)) {
            // A vertical point sweep has a zero-width time interval. Intersect
            // the plane once rather than comparing rounded entry and exit times.
            auto side = [&](glm::vec3 u, glm::vec3 v) { return glm::cross(v - u, start - u).y; };
            if (side(a, b) < 0 || side(b, c) < 0 || side(c, a) < 0)
                continue;
            float const height =
                a.y - (normal.x * (start.x - a.x) + normal.z * (start.z - a.z)) / normal.y;
            float const time = (height - start.y) / delta.y;
            if (time >= 0 && time <= 1 && (!best || time < best->time))
                best = TerrainHit{time, height, glm::normalize(normal)};
            continue;
        }
        float enter = 0, leave = best ? best->time : 1.F;
        // At a rim the limiting axis can be a box face or edge, even for
        // a triangle whose face normal points away from horizontal movement.
        auto contact = normal;
        auto separates = [&](glm::vec3 axis) {
            float const u = glm::dot(a - start, axis), v = glm::dot(b - start, axis),
                        w = glm::dot(c - start, axis);
            float const extent = glm::dot(radius, glm::abs(axis));
            float lo = std::min({u, v, w}) - extent, hi = std::max({u, v, w}) + extent;
            float const speed = glm::dot(axis, delta);
            if (speed == 0)
                return lo > 0 || hi < 0;
            lo /= speed;
            hi /= speed;
            if (lo > hi)
                std::swap(lo, hi);
            // A vertical wall can be hit on its top edge. Its face
            // normal alone would discard that support after the sweep.
            if ((body || (vertical && normal.y == 0)) && lo >= enter)
                contact = speed > 0 ? -axis : axis;
            enter = std::max(enter, lo);
            leave = std::min(leave, hi);
            return enter > leave;
        };
        if (separates(normal))
            continue;
        bool missed = false;
        for (int i = 0; i < 3; ++i) {
            glm::vec3 axis{0};
            axis[i] = 1;
            if (separates(axis) || separates(glm::cross(axis, b - a)) ||
                separates(glm::cross(axis, c - b)) || separates(glm::cross(axis, a - c))) {
                missed = true;
                break;
            }
        }
        if (!missed && (!vertical || contact.y != 0))
            best = TerrainHit{enter, start.y + enter * delta.y, glm::normalize(contact)};
    }
    return best;
}

struct Contact {
    float time = 1.0F;
    glm::vec2 normal{0.0F};
};

// Slab intersection against an expanded obstacle. Parallel motion exactly on an
// edge is allowed, so sliding does not stick. A point-sized corner touch is harmless.
std::optional<Contact> sweep(glm::vec2 position, glm::vec2 delta, GroundBounds obstacle)
{
    float enter = -std::numeric_limits<float>::infinity();
    float leave = std::numeric_limits<float>::infinity();
    glm::vec2 normal{0.0F};
    for (int axis = 0; axis < 2; ++axis) {
        if (delta[axis] == 0.0F) {
            if (position[axis] <= obstacle.min[axis] || position[axis] >= obstacle.max[axis])
                return std::nullopt;
            continue;
        }
        float const first = (obstacle.min[axis] - position[axis]) / delta[axis];
        float const second = (obstacle.max[axis] - position[axis]) / delta[axis];
        float const near = std::min(first, second);
        if (near > enter) {
            enter = near;
            normal = glm::vec2{0.0F};
            normal[axis] = delta[axis] > 0.0F ? -1.0F : 1.0F;
        }
        leave = std::min(leave, std::max(first, second));
    }
    if (enter < 0.0F || enter > 1.0F || enter >= leave || leave <= 0.0F)
        return std::nullopt;
    return Contact{enter, normal};
}

template <typename Visit>
void visit_terrain_obstacles(Continent const &continent, GroundBounds query, Visit visit)
{
    auto const columns = continent.columns();
    auto const rows = continent.rows();
    glm::vec2 const grid_max{static_cast<float>(columns - 1), static_cast<float>(rows - 1)};
    // Include neighbouring cells: subtraction at a large world origin can round a
    // grazing body onto a grid edge. The exact overlap/sweep still rejects misses.
    auto const first =
        glm::clamp(glm::floor((query.min - continent.bounds().min) / continent.tile_size()) - 1.0F,
                   glm::vec2{0.0F}, grid_max);
    auto const last =
        glm::clamp(glm::floor((query.max - continent.bounds().min) / continent.tile_size()) + 1.0F,
                   glm::vec2{0.0F}, grid_max);
    for (auto z = static_cast<std::size_t>(first.y); z <= static_cast<std::size_t>(last.y); ++z) {
        for (auto x = static_cast<std::size_t>(first.x); x <= static_cast<std::size_t>(last.x);
             ++x) {
            if (continent.terrain_walkable(x, z))
                continue;
            auto const min =
                continent.bounds().min +
                glm::vec2{static_cast<float>(x), static_cast<float>(z)} * continent.tile_size();
            visit(GroundBounds{min, min + continent.tile_size()});
        }
    }
}

} // namespace

namespace {
glm::ivec2 cell(glm::vec2 point)
{
    return glm::ivec2(glm::floor(point / 4.F));
}

std::uint64_t cell_key(glm::ivec2 p)
{
    return (static_cast<std::uint64_t>(p.x) << 32) | static_cast<std::uint32_t>(p.y);
}

std::uint64_t body_cell(CharacterObstacle const &body)
{
    return cell_key(cell({body.feet.x, body.feet.z}));
}

bool intersects(CharacterObstacle const &body, GroundBounds area)
{
    return body.height > 0 && body.feet.x + body.radius >= area.min.x &&
           body.feet.x - body.radius <= area.max.x && body.feet.z + body.radius >= area.min.y &&
           body.feet.z - body.radius <= area.max.y;
}
} // namespace

CharacterGrid::CharacterGrid(std::span<CharacterObstacle> bodies, std::uint64_t revision)
    : bodies_(bodies), revision_(revision)
{
    cells_.reserve(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        cells_[body_cell(bodies[i])].push_back(i);
        radius_ = std::max(radius_, bodies[i].radius);
    }
}

void CharacterGrid::publish(std::size_t index, CharacterObstacle body)
{
    auto const old = body_cell(bodies_[index]);
    auto const next = body_cell(body);
    if (old != next) {
        std::erase(cells_.at(old), index);
        cells_[next].push_back(index);
    }
    bodies_[index] = body;
    radius_ = std::max(radius_, body.radius);
}

void CharacterGrid::query(GroundBounds area, std::vector<CharacterObstacle> &result) const
{
    result.clear();
    if (bodies_.empty())
        return;
    auto const low = cell(area.min - radius_);
    auto const high = cell(area.max + radius_);
    std::vector<std::size_t> indices;
    for (int x = low.x; x <= high.x; ++x)
        for (int z = low.y; z <= high.y; ++z)
            if (auto it = cells_.find(cell_key({x, z})); it != cells_.end())
                for (auto i : it->second) {
                    if (intersects(bodies_[i], area))
                        indices.push_back(i);
                }
    // Only actual overlaps need the stable roster tie break.
    std::ranges::sort(indices);
    result.reserve(indices.size());
    for (auto i : indices)
        result.push_back(bodies_[i]);
}

WorldCollision::WorldCollision(Continent const &continent, std::span<Tree const> trees,
                               std::span<OreNode const> ores, Terrain const *terrain,
                               std::span<CharacterObstacle const> characters,
                               CharacterGrid const *grid, bool distant)
    : continent_(&continent), characters_(characters), grid_(grid), distant_(distant),
      terrain_(terrain ? *terrain : Terrain{}), ores_(ores), trees_(trees)
{
    // Map-only queries have no session snapshot and use the initial defenses.
    if (!terrain && (!continent.city_walls().empty() || !continent.defenses().empty())) {
        Construction initial;
        initial.seed_walls(continent, ConstructionSettings{}.stone_wall);
        initial.seed_defenses(continent, {});
        terrain_.set_structures(initial.collision_boxes());
    }
}

std::optional<GroundSample> WorldCollision::terrain_below(glm::vec3 feet, float distance,
                                                          float radius) const
{
    float travel = distance;
    if (distance > 4) {
        float bottom = std::min(terrain_.lowest_edit(), continent_->geography({feet.x, feet.z}).x);
        for (auto const &r : continent_->rivers())
            bottom = std::min(bottom, -r.depth - Terrain::spacing);
        for (auto const &t : continent_->tunnels())
            bottom = std::min(bottom, std::min(t.from.y, t.to.y) - t.radius);
        travel = std::min(distance, std::max(0.F, feet.y - bottom + 1.F));
    }
    glm::vec3 const delta{0, -travel, 0};
    auto const hit = terrain_sweep({*continent_, terrain_}, feet, delta, {radius, 0, radius}, false,
                                   &support_cache_);
    if (!hit || hit->normal.y <= 0)
        return std::nullopt;
    return GroundSample{hit->height, hit->normal};
}

std::optional<float> WorldCollision::ground_height(glm::vec2 position) const
{
    return continent_->ground_height(position);
}

std::optional<GroundSample> WorldCollision::support_below(glm::vec3 feet, float max_distance,
                                                          float footprint_radius) const
{
    if (!finite(feet) || !std::isfinite(max_distance) || max_distance < 0.0F ||
        !std::isfinite(footprint_radius) || footprint_radius < 0.0F)
        throw Error("invalid ground support query");

    constexpr float tolerance = 0.001F;
    float const lowest = feet.y - max_distance - tolerance;
    float const highest = feet.y + tolerance;

    std::optional<GroundSample> best;
    auto consider = [&](GroundSample sample) {
        if (sample.height < lowest || sample.height > highest)
            return;
        if (!best || sample.height > best->height)
            best = sample;
    };

    if (auto const support = terrain_below({feet.x, highest, feet.z}, max_distance + 2 * tolerance,
                                           footprint_radius))
        consider(*support);
    for (auto index : continent_->collision_candidates({feet.x, feet.z}, footprint_radius)) {
        auto const &block = continent_->blocks()[index];
        if (!block.walkable_top && !(block.solid && block.shape == BlockShape::Box))
            continue;
        if (feet.x + footprint_radius <= block.min.x || feet.x - footprint_radius >= block.max.x ||
            feet.z + footprint_radius <= block.min.z || feet.z - footprint_radius >= block.max.z ||
            removed(block, terrain_, trees_))
            continue;
        consider({.height = block.max.y, .normal = {0.0F, 1.0F, 0.0F}});
    }
    any_environment_box(
        *continent_, terrain_, trees_, ores_,
        {glm::vec2{feet.x, feet.z} - footprint_radius,
         glm::vec2{feet.x, feet.z} + footprint_radius},
        [&](glm::vec3 min, glm::vec3 max) {
            if (feet.x + footprint_radius > min.x && feet.x - footprint_radius < max.x &&
                feet.z + footprint_radius > min.z && feet.z - footprint_radius < max.z)
                consider({.height = max.y, .normal = {0, 1, 0}});
            return false;
        });
    return best;
}

std::optional<float> WorldCollision::ceiling_above(glm::vec3 head, float max_distance,
                                                   float footprint_radius) const
{
    if (!finite(head) || !std::isfinite(max_distance) || max_distance < 0.0F ||
        !std::isfinite(footprint_radius) || footprint_radius < 0.0F)
        throw Error("invalid ceiling query");
    std::optional<float> lowest;
    glm::vec3 const footprint{footprint_radius, 0, footprint_radius};
    if (auto hit = terrain_sweep({*continent_, terrain_}, head, {0, max_distance, 0}, footprint);
        hit && hit->normal.y < 0)
        lowest = head.y + max_distance * hit->time;
    for (auto index : continent_->collision_candidates({head.x, head.z}, footprint_radius)) {
        auto const &block = continent_->blocks()[index];
        if (!block.solid || block.min.y < head.y || block.min.y - head.y > max_distance ||
            head.x + footprint_radius <= block.min.x || head.x - footprint_radius >= block.max.x ||
            head.z + footprint_radius <= block.min.z || head.z - footprint_radius >= block.max.z ||
            removed(block, terrain_, trees_))
            continue;
        if (!lowest || block.min.y < *lowest)
            lowest = block.min.y;
    }
    any_environment_box(*continent_, terrain_, trees_, ores_,
                        {glm::vec2{head.x, head.z} - footprint_radius,
                         glm::vec2{head.x, head.z} + footprint_radius},
                        [&](glm::vec3 min, glm::vec3 max) {
                            if (min.y >= head.y && min.y - head.y <= max_distance &&
                                head.x + footprint_radius > min.x &&
                                head.x - footprint_radius < max.x &&
                                head.z + footprint_radius > min.z &&
                                head.z - footprint_radius < max.z && (!lowest || min.y < *lowest))
                                lowest = min.y;
                            return false;
                        });
    return lowest;
}

glm::vec3 WorldCollision::lift_above_obstacles(glm::vec3 feet, float half_width, float height) const
{
    auto candidate = feet;
    auto lift = [&](glm::vec3 low, glm::vec3 high) {
        if (candidate.x + half_width > low.x && candidate.x - half_width < high.x &&
            candidate.z + half_width > low.z && candidate.z - half_width < high.z &&
            candidate.y < high.y && candidate.y + height > low.y)
            candidate.y = high.y;
    };
    for (auto &tree : trees_)
        if (tree.fallen())
            for (auto &box : tree.collision_boxes())
                lift(box.min, box.max);
    for (auto &ore : ores_) {
        auto size = ore.size();
        auto low = ore.position() - glm::vec3{size.x / 2, 0, size.z / 2};
        lift(low, low + size);
    }
    return candidate != feet && can_stand(candidate, half_width, height) ? candidate : feet;
}

bool WorldCollision::can_stand(glm::vec3 feet, float half_width, float height) const
{
    return can_fit(feet, glm::vec2{half_width}, height);
}

bool WorldCollision::can_fit(glm::vec3 feet, glm::vec2 half_width, float height) const
{
    if (!finite(feet) || !finite(half_width) || !std::isfinite(height) || half_width.x <= 0.0F ||
        half_width.y <= 0.0F || height <= 0.0F)
        return false;
    glm::vec2 const position{feet.x, feet.z};
    auto const area = continent_->bounds();
    if (glm::any(glm::lessThan(position - half_width, area.min)) ||
        glm::any(glm::greaterThan(position + half_width, area.max)))
        return false;
    bool blocked = false;
    glm::vec3 const center = feet + glm::vec3(0, height * 0.5F, 0);
    glm::vec3 const radius{half_width.x, height * 0.5F, half_width.y};
    if (terrain_sweep({*continent_, terrain_}, center, {}, radius * 0.999F, true, &body_cache_))
        return false;
    if (terrain_.sample(*continent_, glm::ivec3(glm::round(center / Terrain::spacing))).density < 0)
        return false;
    visit_terrain_obstacles(*continent_, {position - half_width, position + half_width},
                            [&](GroundBounds obstacle) {
                                blocked = blocked || overlaps(position, half_width, obstacle);
                            });
    if (blocked)
        return false;
    for (auto index :
         continent_->collision_candidates(position, std::max(half_width.x, half_width.y))) {
        auto const &block = continent_->blocks()[index];
        if (block.solid && block.max.y > feet.y && block.min.y < feet.y + height &&
            overlaps(position, half_width,
                     {{block.min.x, block.min.z}, {block.max.x, block.max.z}}) &&
            !removed(block, terrain_, trees_))
            return false;
    }
    if (any_environment_box(
            *continent_, terrain_, trees_, ores_, {position - half_width, position + half_width},
            [&](glm::vec3 min, glm::vec3 max) {
                return max.y > feet.y && min.y < feet.y + height &&
                       overlaps(position, half_width, {{min.x, min.z}, {max.x, max.z}});
            }))
        return false;
    return true;
}

// Distant walkers still advance each tick. Amortize terrain work over the
// next stretch of open ground, never over an encounter with a moving body.
bool WorldCollision::travel(TravelCorridor &corridor, glm::vec3 &feet, glm::vec2 displacement,
                            float half_width, float height) const
{
    auto const revision = geometry_revision();
    float const distance = glm::length(displacement);
    constexpr float lookahead = 2.F;
    if (!revision || !(distance > 0 && distance <= lookahead))
        return false;
    glm::vec2 const start{feet.x, feet.z};
    auto const end = start + displacement;
    auto const low = glm::min(start, end), high = glm::max(start, end);
    std::vector<CharacterObstacle> others;
    grid_->query({low - half_width, high + half_width}, others);
    for (auto const &other : others) {
        glm::vec2 const p{other.feet.x, other.feet.z};
        auto const d = p - glm::clamp(p, low, high);
        auto const radius = half_width + other.radius;
        if (glm::dot(d, d) <= radius * radius)
            return false;
    }
    if (corridor.revision != revision || corridor.half_width != half_width ||
        glm::any(glm::lessThan(low, corridor.low)) ||
        glm::any(glm::greaterThan(high, corridor.high))) {
        auto const goal = start + displacement * (lookahead / distance);
        auto const a = glm::min(start, goal) - .05F, b = glm::max(start, goal) + .05F;
        GroundBounds const area{a - half_width, b + half_width};
        auto const limits = continent_->bounds();
        if (glm::any(glm::lessThan(area.min, limits.min)) ||
            glm::any(glm::greaterThan(area.max, limits.max)) || !continent_->tunnels().empty() ||
            terrain_.overlaps({area.min.x, feet.y - 2.F, area.min.y},
                              {area.max.x, feet.y + height + 2.F, area.max.y}))
            return false;
        bool blocked = false;
        auto overlaps_area = [&](GroundBounds box) {
            return glm::all(glm::lessThanEqual(box.min, area.max)) &&
                   glm::all(glm::greaterThanEqual(box.max, area.min));
        };
        visit_terrain_obstacles(*continent_, area,
                                [&](GroundBounds box) { blocked |= overlaps_area(box); });
        auto intersects = [&](glm::vec3 min, glm::vec3 max) {
            return overlaps_area({{min.x, min.z}, {max.x, max.z}});
        };
        if (blocked || any_environment_box(*continent_, terrain_, trees_, ores_, area, intersects))
            return false;
        for (auto index : continent_->collision_candidates(start, lookahead + half_width + .1F)) {
            auto const &box = continent_->blocks()[index];
            if (intersects(box.min, box.max))
                return false;
        }
        // Bound both horizontal derivatives on the actual collision lattice.
        // The Freudenthal triangles interpolate neighbouring columns, so a
        // shallow slope on each edge excludes cliffs within the corridor.
        if (std::abs(Terrain::relief(*continent_, start) - feet.y) > .25F)
            return false;
        auto const first = glm::ivec2(glm::floor(area.min / Terrain::spacing));
        auto const last = glm::ivec2(glm::ceil(area.max / Terrain::spacing));
        // Geography is bilinear inside a tile. Its largest absolute X/Z
        // derivatives occur on the four edges, including across tile seams.
        constexpr float grade = .32F;
        if (continent_->hills().empty() && continent_->rivers().empty() &&
            continent_->pilgrim_path().empty()) {
            auto const size = continent_->tile_size();
            auto const lo =
                glm::ivec2(glm::floor((glm::vec2(first) * Terrain::spacing - limits.min) / size));
            auto const hi =
                glm::ivec2(glm::floor((glm::vec2(last) * Terrain::spacing - limits.min) / size));
            for (int z = lo.y; z <= hi.y; ++z)
                for (int x = lo.x; x <= hi.x; ++x) {
                    auto const p = limits.min + glm::vec2{x, z} * size;
                    auto const h00 = continent_->geography(p).x;
                    auto const h10 = continent_->geography(p + glm::vec2{size, 0}).x;
                    auto const h01 = continent_->geography(p + glm::vec2{0, size}).x;
                    auto const h11 = continent_->geography(p + size).x;
                    if (std::max({std::abs(h00 - h10), std::abs(h00 - h01), std::abs(h11 - h10),
                                  std::abs(h11 - h01)}) > grade * size)
                        return false;
                }
        }
        else {
            std::vector<float> row(last.x - first.x + 1);
            for (int z = first.y; z <= last.y; ++z) {
                for (int x = first.x; x <= last.x; ++x) {
                    auto const i = x - first.x;
                    auto const h = Terrain::relief(*continent_, glm::vec2{x, z} * Terrain::spacing);
                    constexpr float rise = grade * Terrain::spacing;
                    if ((x > first.x && std::abs(row[i - 1] - h) > rise) ||
                        (z > first.y && std::abs(row[i] - h) > rise))
                        return false;
                    row[i] = h;
                }
            }
        }
        corridor = {a, b, half_width, revision};
    }
    feet = {end.x, Terrain::relief(*continent_, end), end.y};
    return true;
}

glm::vec3 WorldCollision::move(glm::vec3 feet, glm::vec2 displacement, float half_width,
                               float height) const
{
    if (!finite(displacement) || !can_stand(feet, half_width, height))
        throw Error(
            "invalid continent move: feet=({},{},{}) displacement=({},{}) half_width={} height={}",
            feet.x, feet.y, feet.z, displacement.x, displacement.y, half_width, height);
    glm::vec2 position{feet.x, feet.z};
    glm::vec2 remaining = displacement;
    GroundBounds const limits{continent_->bounds().min + half_width,
                              continent_->bounds().max - half_width};
    std::vector<CharacterObstacle> nearby;
    for (int iteration = 0; iteration < 4 && glm::dot(remaining, remaining) > 1e-12F; ++iteration) {
        Contact contact;
        for (int axis = 0; axis < 2; ++axis) {
            if (remaining[axis] == 0.0F)
                continue;
            float const boundary = remaining[axis] > 0.0F ? limits.max[axis] : limits.min[axis];
            float const time = (boundary - position[axis]) / remaining[axis];
            if (time >= 0.0F && time < contact.time) {
                contact.time = time;
                contact.normal = glm::vec2{0.0F};
                contact.normal[axis] = remaining[axis] > 0.0F ? -1.0F : 1.0F;
            }
        }
        auto consider = [&](GroundBounds obstacle) {
            auto const hit =
                sweep(position, remaining, {obstacle.min - half_width, obstacle.max + half_width});
            if (hit && hit->time < contact.time)
                contact = *hit;
        };
        glm::vec3 const center{position.x, feet.y + height * 0.5F, position.y};
        // Sweep the full width. The inset in can_stand absorbs rounding
        // when a grazing slide starts closer to a wall than the contact gap.
        glm::vec3 const radius{half_width, height * 0.5F * 0.999F, half_width};
        glm::vec3 const delta{remaining.x, 0, remaining.y};
        if (auto hit =
                terrain_sweep({*continent_, terrain_}, center, delta, radius, true, &body_cache_);
            hit && hit->time < contact.time) {
            glm::vec2 const horizontal{hit->normal.x, hit->normal.z};
            if (glm::length(horizontal) > 0)
                contact = {hit->time, glm::normalize(horizontal)};
        }
        GroundBounds const sweep_area{glm::min(position, position + remaining) - half_width,
                                      glm::max(position, position + remaining) + half_width};
        // Sweep the centre against the combined radii. Existing overlaps can separate
        // freely, but moving deeper into an occupied body is blocked at time zero.
        if (grid_)
            grid_->query(sweep_area, nearby);
        for (auto const &other : grid_ ? std::span<CharacterObstacle const>(nearby) : characters_) {
            if ((!grid_ && !intersects(other, sweep_area)) ||
                feet.y >= other.feet.y + other.height || feet.y + height <= other.feet.y)
                continue;
            auto const offset = position - glm::vec2{other.feet.x, other.feet.z};
            float const approach = -glm::dot(offset, remaining);
            if (approach <= 0)
                continue;
            float const distance = half_width + other.radius;
            float const separation = glm::dot(offset, offset) - distance * distance;
            float const determinant =
                approach * approach - glm::dot(remaining, remaining) * separation;
            if (determinant <= 0)
                continue;
            float const time = std::max(0.F, separation / (approach + std::sqrt(determinant)));
            if (time < contact.time)
                contact = {time, glm::normalize(offset + time * remaining)};
        }
        visit_terrain_obstacles(*continent_, sweep_area, consider);
        for (auto index :
             continent_->collision_candidates(position, half_width + glm::length(remaining))) {
            auto const &block = continent_->blocks()[index];
            if (block.solid && block.max.y > feet.y && block.min.y < feet.y + height &&
                !removed(block, terrain_, trees_))
                consider({{block.min.x, block.min.z}, {block.max.x, block.max.z}});
        }
        any_environment_box(*continent_, terrain_, trees_, ores_, sweep_area,
                            [&](glm::vec3 min, glm::vec3 max) {
                                if (max.y > feet.y && min.y < feet.y + height)
                                    consider({{min.x, min.z}, {max.x, max.z}});
                                return false;
                            });
        if (contact.time == 1.0F) {
            position += remaining;
            break;
        }
        // Clearance is measured along the separating normal. Subtracting a
        // distance along the path loses that clearance on grazing contacts.
        float const approach = -glm::dot(remaining, contact.normal);
        if (approach <= 0)
            break;
        float const gap =
            std::max(0.0001F, 2 * std::numeric_limits<float>::epsilon() *
                                  std::max(std::abs(position.x), std::abs(position.y)));
        float const safe_time = std::max(0.0F, contact.time - gap / approach);
        position += remaining * safe_time;
        remaining *= 1.0F - safe_time;
        remaining -= contact.normal * glm::dot(remaining, contact.normal);
    }
    position = glm::clamp(position, limits.min, limits.max);
    return {position.x, feet.y, position.y};
}

} // namespace lc1

namespace lc1 {
std::optional<float> segment_box_fraction(glm::vec3 from, glm::vec3 to, glm::vec3 min,
                                          glm::vec3 max)
{
    auto const delta = to - from;
    float enter = 0;
    float leave = 1;
    for (int axis = 0; axis < 3; ++axis) {
        if (delta[axis] == 0) {
            if (from[axis] < min[axis] || from[axis] > max[axis])
                return std::nullopt;
        }
        else {
            float const a = (min[axis] - from[axis]) / delta[axis];
            float const b = (max[axis] - from[axis]) / delta[axis];
            enter = std::max(enter, std::min(a, b));
            leave = std::min(leave, std::max(a, b));
            if (enter > leave)
                return std::nullopt;
        }
    }
    return enter;
}

float WorldCollision::camera_fraction(glm::vec3 from, glm::vec3 to, float radius) const
{
    if (!finite(from) || !finite(to) || !std::isfinite(radius) || radius <= 0)
        throw Error("invalid camera sweep");
    float fraction = 1;
    auto const area = segment_area(from, to, radius);
    for (auto id : segment_candidates(*continent_, area)) {
        auto const &block = continent_->blocks()[id];
        if (!block.solid || removed(block, terrain_, trees_))
            continue;
        if (auto hit = segment_box_fraction(from, to, block.min - glm::vec3{radius},
                                            block.max + glm::vec3{radius}))
            fraction = std::min(fraction, *hit);
    }
    any_environment_box(*continent_, terrain_, trees_, ores_, area,
                        [&](glm::vec3 min, glm::vec3 max) {
                            if (auto hit = segment_box_fraction(from, to, min - glm::vec3{radius},
                                                                max + glm::vec3{radius}))
                                fraction = std::min(fraction, *hit);
                            return false;
                        });
    if (auto hit = terrain_sweep({*continent_, terrain_}, from, to - from, glm::vec3(radius)))
        fraction = std::min(fraction, hit->time);
    return fraction;
}

std::optional<TerrainEdit> WorldCollision::shovel_stroke(glm::vec3 eye, glm::vec3 reach,
                                                         bool fill) const
{
    // Give an oblique sweep a finite contact interval on triangle edges.
    constexpr float tip = 0.001F;
    auto const hit = terrain_sweep({*continent_, terrain_}, eye, reach, glm::vec3{tip});
    if (!hit || segment_blocked(eye, eye + reach * (hit->time * 0.999F), tip))
        return std::nullopt;
    auto const point = eye + reach * hit->time - hit->normal * tip;
    // Offset the sphere along the surface normal to leave a shallow, rounded scoop.
    constexpr float radius = 0.82F;
    constexpr float depth = 0.30F;
    auto const normal = terrain_.surface_normal(*continent_, point);
    auto const center = point + normal * (fill ? depth - radius : radius - depth);
    return TerrainEdit{.from = center,
                       .to = center,
                       .radius = radius,
                       .power = 1.F,
                       .fill = fill ? TerrainMaterial::Soil : TerrainMaterial::Air,
                       .direction = reach,
                       .require_material_change = true,
                       .blend = 0.30F};
}

bool WorldCollision::segment_blocked(glm::vec3 from, glm::vec3 to, float radius,
                                     std::uint32_t ignored_tree, std::uint32_t ignored_ore) const
{
    // A target resting on the surface is visible up to the endpoint.
    if (auto hit = terrain_sweep({*continent_, terrain_}, from, to - from, glm::vec3(radius));
        hit && hit->time < 1.F)
        return true;
    auto const area = segment_area(from, to, radius);
    for (auto id : segment_candidates(*continent_, area)) {
        auto const &block = continent_->blocks()[id];
        if (block.solid && !removed(block, terrain_, trees_) &&
            segment_box_fraction(from, to, block.min - glm::vec3{radius},
                                 block.max + glm::vec3{radius}))
            return true;
    }
    return any_environment_box(
        *continent_, terrain_, trees_, ores_, area,
        [&](glm::vec3 min, glm::vec3 max) {
            return segment_box_fraction(from, to, min - glm::vec3{radius}, max + glm::vec3{radius})
                .has_value();
        },
        ignored_tree, ignored_ore);
}
} // namespace lc1
