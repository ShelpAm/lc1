#include "lc1/game/continent/view.hpp"

#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/continent/terrain-lod.hpp"
#include "lc1/game/terrain/ground-noise.hpp"
#include "lc1/game/world/tree-presentation.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>
#include <unordered_map>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <spdlog/spdlog.h>

namespace lc1 {
namespace {

constexpr float ground_texture_metres = 4.0F;

struct GroundFinish {
    glm::vec3 color;
    float paving = 0.F;
    float soil = 0.F; // Bare or grass-covered soil.

    void overlay(GroundFinish layer, float coverage)
    {
        color = glm::mix(color, layer.color, coverage);
        paving = glm::mix(paving, layer.paving, coverage);
        soil = glm::mix(soil, layer.soil, coverage);
    }
};

struct Geometry {
    glm::vec3 origin;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    // u cross v points outwards: every generated face uses the same winding convention.
    void quad(glm::vec3 point, glm::vec3 u, glm::vec3 v, glm::vec3 color)
    {
        auto const first = static_cast<std::uint32_t>(vertices.size());
        auto const normal = glm::normalize(glm::cross(u, v));
        point -= origin;
        vertices.push_back({point, normal, color, {0.0F, 0.0F}});
        vertices.push_back({point + u, normal, color, {1.0F, 0.0F}});
        vertices.push_back({point + u + v, normal, color, {1.0F, 1.0F}});
        vertices.push_back({point + v, normal, color, {0.0F, 1.0F}});
        for (std::uint32_t offset : {0U, 1U, 2U, 0U, 2U, 3U})
            indices.push_back(first + offset);
    }

    void triangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 color, bool two_sided = false)
    {
        auto const first = static_cast<std::uint32_t>(vertices.size());
        auto const normal = glm::normalize(glm::cross(b - a, c - a));
        vertices.push_back(
            {.position = a - origin, .normal = normal, .color = color, .uv = {0, 0}});
        vertices.push_back(
            {.position = b - origin, .normal = normal, .color = color, .uv = {0, 0}});
        vertices.push_back(
            {.position = c - origin, .normal = normal, .color = color, .uv = {0, 0}});
        indices.insert(indices.end(), {first, first + 1, first + 2});
        if (two_sided) {
            vertices.push_back(
                {.position = c - origin, .normal = -normal, .color = color, .uv = {0, 0}});
            vertices.push_back(
                {.position = b - origin, .normal = -normal, .color = color, .uv = {0, 0}});
            vertices.push_back(
                {.position = a - origin, .normal = -normal, .color = color, .uv = {0, 0}});
            indices.insert(indices.end(), {first + 3, first + 4, first + 5});
        }
    }

    void box(glm::vec3 min, glm::vec3 max, glm::vec3 color)
    {
        glm::vec3 const size = max - min;
        quad({max.x, min.y, max.z}, {0, 0, -size.z}, {0, size.y, 0}, color);
        quad({min.x, min.y, min.z}, {0, 0, size.z}, {0, size.y, 0}, color);
        quad({min.x, min.y, max.z}, {size.x, 0, 0}, {0, size.y, 0}, color);
        quad({max.x, min.y, min.z}, {-size.x, 0, 0}, {0, size.y, 0}, color);
        quad({min.x, max.y, max.z}, {size.x, 0, 0}, {0, 0, -size.z}, color);
        quad({min.x, min.y, min.z}, {size.x, 0, 0}, {0, 0, size.z}, color);
    }

    void ellipsoid(glm::vec3 center, glm::vec3 radii, glm::vec3 color)
    {
        constexpr int slices = 10, rings = 6;
        auto point = [&](int slice, int ring) {
            float const yaw = 2 * std::numbers::pi_v<float> * (slice % slices) / slices;
            float const pitch = std::numbers::pi_v<float> * (float(ring) / rings - 0.5F);
            return center + radii * glm::vec3{std::cos(pitch) * std::cos(yaw), std::sin(pitch),
                                              std::cos(pitch) * std::sin(yaw)};
        };
        for (int i = 0; i < slices; ++i)
            for (int j = 0; j < rings; ++j) {
                auto const a = point(i, j), b = point(i + 1, j), c = point(i, j + 1),
                           d = point(i + 1, j + 1);
                if (j > 0)
                    triangle(a, c, b, color);
                if (j < rings - 1)
                    triangle(b, c, d, color);
            }
    }

    void terrain_vertex(glm::vec3 point, glm::vec3 normal, GroundFinish finish)
    {
        // Triplanar terrain samples world coordinates, leaving UV for surface coverage.
        vertices.push_back({.position = point - origin,
                            .normal = normal,
                            .color = finish.color,
                            .uv = {finish.paving, finish.soil}});
    }
};

glm::vec3 color_of(ContinentSurface surface)
{
    switch (surface) {
    case ContinentSurface::Grass:
        return {0.20F, 0.32F, 0.13F};
    case ContinentSurface::Road:
        return {0.48F, 0.35F, 0.20F};
    case ContinentSurface::Stone:
        return {0.42F, 0.44F, 0.43F};
    case ContinentSurface::Plaster:
        return {0.78F, 0.68F, 0.49F};
    case ContinentSurface::Roof:
        return {0.32F, 0.10F, 0.055F};
    case ContinentSurface::Wood:
        return {0.14F, 0.065F, 0.025F};
    case ContinentSurface::Window:
        return {0.045F, 0.095F, 0.12F};
    case ContinentSurface::Foliage:
        return {0.13F, 0.29F, 0.07F};
    case ContinentSurface::Canvas:
        return {0.63F, 0.55F, 0.30F};
    }
    return {1.0F, 0.0F, 1.0F};
}

glm::vec3 terrain_color(RegionType type)
{
    switch (type) {
    case RegionType::Plain:
        return color_of(ContinentSurface::Grass);
    case RegionType::Forest:
        return {0.10F, 0.22F, 0.08F};
    case RegionType::Mountain:
        return {0.35F, 0.34F, 0.31F};
    case RegionType::Wasteland:
        return {0.61F, 0.32F, 0.125F};
    case RegionType::Tundra:
        return {0.62F, 0.72F, 0.76F};
    case RegionType::Highlands:
        return {0.32F, 0.35F, 0.37F};
    case RegionType::Taiga:
        return {0.15F, 0.26F, 0.24F};
    case RegionType::Archipelago:
        return {0.69F, 0.56F, 0.31F};
    case RegionType::Sea:
        return {0.06F, 0.22F, 0.34F};
    }
    return {1.0F, 0.0F, 1.0F};
}

float road_distance(Road const &road, glm::vec2 point)
{
    float distance = std::numeric_limits<float>::max();
    for (std::size_t i = 1; i < road.points.size(); ++i) {
        auto const start = road.points[i - 1];
        auto const delta = road.points[i] - start;
        float const t =
            glm::clamp(glm::dot(point - start, delta) / glm::dot(delta, delta), 0.0F, 1.0F);
        distance = std::min(distance, glm::distance(point, start + t * delta));
    }
    return distance;
}

// Signed distance to the rectangle: negative inside, positive outside.
float patch_distance(GroundPatch const &patch, glm::vec2 point)
{
    auto const delta = glm::abs(point - (patch.bounds.min + patch.bounds.max) * 0.5F) -
                       (patch.bounds.max - patch.bounds.min) * 0.5F;
    return glm::length(glm::max(delta, glm::vec2{0.0F})) +
           std::min(std::max(delta.x, delta.y), 0.0F);
}

constexpr float terrain_side = Terrain::spacing * Terrain::brick_cells;
constexpr float slope_spacing = TerrainNode::border_spacing;
using Columns = std::map<std::pair<int, int>, std::set<int>>;

float snow_retention(Continent const &land, glm::vec2 point, float height, glm::vec3 normal,
                     float meadow, float flecks)
{
    float const up = normal.y;
    float const reach = 2.F * land.tile_size();
    auto const dx = glm::vec2{reach, 0}, dz = glm::vec2{0, reach};
    float const surrounding = (land.geography(point - dx).x + land.geography(point + dx).x +
                               land.geography(point - dz).x + land.geography(point + dz).x) *
                              .25F;
    float const convex = glm::clamp((height - surrounding) / reach, -.4F, .4F);
    float const windward = glm::dot(glm::vec2{normal.x, normal.z}, glm::vec2{-.8F, -.6F});
    float const shelter =
        up - .17F * windward - .62F * convex + .34F * (meadow - .5F) + .13F * (flecks - .5F);
    return glm::smoothstep(.67F, .98F, shelter) * glm::smoothstep(.45F, .8F, up);
}

std::vector<Road const *> nearby_roads(Continent const &continent, GroundBounds bounds,
                                       float margin)
{
    std::vector<Road const *> roads;
    auto const center = (bounds.min + bounds.max) * .5F;
    auto const reach = glm::distance(center, bounds.max) + margin;
    for (auto const &road : continent.roads())
        if (road_distance(road, center) < reach + road.width * .5F)
            roads.push_back(&road);
    return roads;
}

struct GroundPaint {
    std::vector<GroundPatch> patches;
    std::vector<Road const *> roads;
    std::vector<River const *> streams;
    Continent const &land;

    GroundPaint(Continent const &continent, GroundBounds bounds)
        : roads(nearby_roads(continent, bounds, 1.2F)), land(continent)
    {
        auto const center = (bounds.min + bounds.max) * 0.5F;
        auto const reach = glm::distance(center, bounds.max) + 1.2F;
        for (auto const &r : continent.rivers()) {
            if (glm::all(glm::greaterThan(glm::max(r.from, r.to) + r.radius + 6.F, bounds.min)) &&
                glm::all(glm::lessThan(glm::min(r.from, r.to) - r.radius - 6.F, bounds.max)))
                streams.push_back(&r);
        }
        for (auto const &patch : continent.patches())
            if (patch_distance(patch, center) < reach)
                patches.push_back(patch);
    }

    GroundFinish operator()(glm::vec2 point, float height, glm::vec3 normal,
                            RegionType region) const
    {
        float const up = normal.y;
        auto color = terrain_color(region);
        if (region == RegionType::Sea)
            return {color};
        float const meadow = ground_noise(point / 36.F, 4096);
        float const flecks = ground_noise(point / 7.F, 4096);
        float const dry = glm::smoothstep(0.24F, 0.78F, meadow * 0.7F + flecks * 0.3F);
        if (region == RegionType::Plain || region == RegionType::Forest)
            color *= glm::mix(glm::vec3{0.48F, 0.84F, 0.85F}, glm::vec3{1.65F, 1.18F, 0.72F}, dry);
        bool const arid = region == RegionType::Wasteland;
        if (arid)
            color = glm::mix(glm::vec3{0.51F, 0.17F, 0.045F}, glm::vec3{0.95F, 0.56F, 0.18F}, dry);
        float soil = region == RegionType::Mountain ? 0.F : 1.F;
        if (region == RegionType::Archipelago) {
            soil = glm::smoothstep(0.F, 9.F, height + 4.F * (meadow - 0.5F));
            color = glm::mix(glm::vec3{0.92F, 0.75F, 0.41F}, glm::vec3{0.08F, 0.35F, 0.16F}, soil);
        }
        float const flat = glm::smoothstep(0.64F, 0.96F, up);
        float const rock =
            std::max(1.F - flat, glm::smoothstep(23.F, 84.F, height + 10.F * (meadow - 0.5F)));
        auto const stone =
            arid
                ? glm::mix(glm::vec3{0.43F, 0.10F, 0.025F}, glm::vec3{0.86F, 0.36F, 0.09F},
                           0.5F + 0.5F * std::sin(height * 0.89F + meadow * 2.F))
                : glm::mix(glm::vec3{0.105F, 0.15F, 0.21F}, glm::vec3{0.36F, 0.39F, 0.41F}, flecks);
        // Sediment follows the contour of the slope, broken by local erosion.
        float const strata =
            std::sin(height * 1.25F + point.x * .15F + point.y * .08F + flecks * 4.F);
        GroundFinish finish{.color = color, .soil = soil};
        finish.overlay({stone * (1.F + .14F * strata * (1.F - up))}, rock);
        // Tilted, discontinuous sediment bands on the gorge walls, moss
        // pockets on the shoulder and a narrow wet margin at the stream.
        float margin = 6.F;
        for (auto const *r : streams) {
            auto const axis = r->to - r->from;
            auto const t =
                std::clamp(glm::dot(point - r->from, axis) / glm::dot(axis, axis), 0.F, 1.F);
            margin = std::min(margin, glm::distance(point, r->from + t * axis) - r->radius);
        }
        if (margin < 6.F) {
            float const exposure = 1.F - glm::smoothstep(0.F, 6.F, margin);
            float const layer =
                std::sin(4.1F * height + .54F * point.x - .33F * point.y + flecks * 4.F);
            auto const shale = glm::mix(glm::vec3{.092F, .105F, .11F}, glm::vec3{.38F, .31F, .22F},
                                        glm::smoothstep(-1.F, 1.F, layer) * .58F + flecks * .38F);
            finish.overlay({shale},
                           exposure * std::max(rock, 1.F - glm::smoothstep(-1.F, .6F, margin)));
            finish.color *= .65F + .35F * glm::smoothstep(-1.6F, 1.F, margin);
        }
        // Snow supply increases with altitude. Retention is separate: exposed
        // ribs and steep faces still shed snow above the permanent snowline.
        if (height > 75.F) {
            float const north = 1.F - glm::smoothstep(-11500.F, 2500.F, point.y);
            float const drift = ground_noise(point / 240.F, 4096) - .5F;
            float const elevation = height - glm::mix(248.F, 194.F, north) + 135.F * drift +
                                    69.F * (meadow - .5F) + 27.F * (flecks - .5F);
            if (elevation > 0.F) {
                float const cover = snow_retention(land, point, height, normal, meadow, flecks);
                auto const snow =
                    glm::mix(glm::vec3{.82F, 1.04F, 1.38F}, glm::vec3{1.4F, 1.6F, 1.85F},
                             glm::smoothstep(30.F, 260.F, elevation));
                finish.overlay({snow}, glm::smoothstep(0.F, 205.F, elevation) * cover);
            }
        }
        float const noise = (ground_noise(point / 2.7F, 4096) - 0.5F) * 0.8F +
                            (ground_noise(point / 0.65F, 4096) - 0.5F) * 0.25F;
        float const wander = ground_noise(point / 6.F, 4096) - .5F;
        for (auto const &patch : patches) {
            float const coverage =
                1.0F - glm::smoothstep(
                           -0.65F, 0.35F,
                           patch_distance(patch, point) + noise +
                               (patch.surface == ContinentSurface::Road ? .85F * wander : 0.F));
            auto patch_color = glm::mix(color_of(patch.surface), stone, rock);
            if (patch.surface == ContinentSurface::Road) {
                auto const span = patch.bounds.max - patch.bounds.min;
                int const axis = span.x < span.y ? 0 : 1;
                float const lateral =
                    point[axis] - (patch.bounds.max[axis] + patch.bounds.min[axis]) * .5F;
                float const track =
                    std::abs(std::abs(lateral + .46F * wander + noise * .16F) - .85F);
                float const rut = (1 - glm::smoothstep(.06F, .47F, track)) * (1 - rock);
                patch_color *= 1 - rut * (.5F - .3F * flecks);
            }
            bool const grass_or_dirt =
                patch.surface == ContinentSurface::Grass || patch.surface == ContinentSurface::Road;
            finish.overlay({.color = patch_color,
                            .paving = patch.surface == ContinentSurface::Stone ? flat : 0.F,
                            .soil = grass_or_dirt ? 1.F - rock : 0.F},
                           coverage);
        }
        float coverage = 0.0F;
        float rut = 0.F;
        for (auto const *r : roads) {
            auto const &road = *r;
            float const width = std::min(0.9F, road.width * 0.15F);
            float const center = road_distance(road, point);
            float const distance = center - road.width * 0.5F;
            float const track =
                std::abs(center - std::min(0.85F, road.width * 0.21F) + noise * 0.32F);
            rut = std::max(rut, 1.F - glm::smoothstep(0.08F, 0.62F, track));
            coverage = std::max(
                coverage, 1.0F - glm::smoothstep(-width * 0.65F, width * 0.35F, distance + noise));
        }
        auto const dirt = glm::mix(color_of(ContinentSurface::Road),
                                   glm::vec3{0.25F, 0.155F, 0.08F}, rut * (0.86F - 0.42F * flecks));
        auto const trail = land.trail_sample(point);
        if (trail.w < 2.F) {
            auto const pavers =
                glm::mix(glm::vec3{.29F, .215F, .14F}, glm::vec3{.56F, .45F, .3F}, flecks);
            finish.overlay({pavers}, 1 - glm::smoothstep(.9F, 1.7F, trail.w + noise * .55F));
        }
        finish.overlay({.color = dirt, .soil = 1.F}, coverage);
        finish.color *= 0.88F + 0.24F * flecks;
        return finish;
    }
};

bool touches_relief(Continent const &continent, GroundBounds bounds)
{
    return continent.touches_elevation(bounds) || continent.touches_trail(bounds) ||
           continent.touches_river(bounds) ||
           std::ranges::any_of(continent.hills(), [&](auto const &h) {
               auto const end = h.end.value_or(h.center);
               return glm::all(glm::greaterThan(glm::max(h.center, end) + h.radius, bounds.min)) &&
                      glm::all(glm::lessThan(glm::min(h.center, end) - h.radius, bounds.max));
           });
}

void ground(Geometry &geometry, Continent const &continent, GroundBounds chunk,
            GroundPaint const &paint, Columns const &columns = {}, bool coarse = false)
{
    std::unordered_map<glm::vec3, std::uint32_t> shared;

    // Paint must not introduce arbitrary splits across a curved page.
    bool const hills = touches_relief(continent, chunk);
    std::array<std::vector<float>, 2> edges;
    for (int axis = 0; axis < 2; ++axis) {
        auto &values = edges[axis];
        values = {chunk.min[axis], chunk.max[axis]};
        auto add = [&](float value) {
            if (value > chunk.min[axis] && value < chunk.max[axis])
                values.push_back(value);
        };
        auto const start = continent.bounds().min[axis];
        auto const first = std::floor((chunk.min[axis] - start) / continent.tile_size()) + 1;
        for (float value = start + first * continent.tile_size(); value < chunk.max[axis];
             value += continent.tile_size())
            add(value);
        for (auto const &[column, levels] : columns) {
            float const edge =
                static_cast<float>(axis == 0 ? column.first : column.second) * terrain_side;
            add(edge);
            add(edge + terrain_side);
        }
        if (!coarse && !hills)
            for (auto const &patch : paint.patches) {
                if (glm::any(glm::lessThanEqual(patch.bounds.max, chunk.min)) ||
                    glm::any(glm::greaterThanEqual(patch.bounds.min, chunk.max)))
                    continue;
                add(patch.bounds.min[axis]);
                add(patch.bounds.max[axis]);
            }
        std::ranges::sort(values);
        values.erase(std::unique(values.begin(), values.end()), values.end());
    }
    for (std::size_t z = 1; z < edges[1].size(); ++z) {
        for (std::size_t x = 1; x < edges[0].size(); ++x) {
            glm::vec2 const min{edges[0][x - 1], edges[1][z - 1]};
            glm::vec2 const max{edges[0][x], edges[1][z]};
            glm::vec2 const center = (min + max) * 0.5F;
            auto const column = glm::ivec2(glm::floor(center / terrain_side));
            if (columns.contains({column.x, column.y}))
                continue;
            auto const region = continent.region_at(center)->type;

            auto vertex = [&](glm::vec2 point) {
                auto [entry, inserted] =
                    shared.try_emplace(glm::vec3(point, static_cast<float>(region)),
                                       static_cast<std::uint32_t>(geometry.vertices.size()));
                if (inserted) {
                    auto const sample = continent.exterior(point).value();
                    geometry.terrain_vertex({point.x, sample.height, point.y}, sample.normal,
                                            paint(point, sample.height, sample.normal, region));
                }
                return entry->second;
            };
            bool const curved = hills && touches_relief(continent, {min, max});
            auto emit = [&](this auto const &self, glm::vec2 lo, glm::vec2 hi) -> void {
                auto const middle = (lo + hi) * 0.5F;
                float const size = std::max(hi.x - lo.x, hi.y - lo.y);
                if (!coarse && !curved && size > 0.5F) {
                    float const reach = glm::distance(lo, hi) * 0.5F + 1.2F;
                    bool const road_edge = std::ranges::any_of(paint.roads, [&](auto const *r) {
                        auto const distance = road_distance(*r, middle);
                        return distance < 1.5F + size * 0.71F ||
                               (size > 1 && std::abs(distance - r->width * 0.5F) < reach);
                    });
                    if (road_edge || std::ranges::any_of(paint.patches, [&](auto const &patch) {
                            float const distance = patch_distance(patch, middle);
                            return std::abs(distance) < reach ||
                                   (patch.surface == ContinentSurface::Road && distance < 0);
                        })) {
                        self(lo, middle);
                        self({middle.x, lo.y}, {hi.x, middle.y});
                        self(middle, hi);
                        self({lo.x, middle.y}, {middle.x, hi.y});
                        return;
                    }
                }
                std::array points{glm::vec2{lo.x, hi.y}, hi, glm::vec2{hi.x, lo.y}, lo};
                // Connect a coarse cell to the fine border without splitting
                // its interior edges. Either neighbour can stream in first.
                if (coarse && curved && size > slope_spacing &&
                    (lo.x == chunk.min.x || lo.y == chunk.min.y || hi.x == chunk.max.x ||
                     hi.y == chunk.max.y)) {
                    auto const pivot = vertex(middle);
                    auto prev = vertex(lo);
                    auto from = lo;
                    for (auto to : points) {
                        int const axis = from.x == to.x ? 0 : 1;
                        bool const border =
                            from[axis] == chunk.min[axis] || from[axis] == chunk.max[axis];
                        int const parts = border ? static_cast<int>(std::ceil(
                                                       glm::distance(from, to) / slope_spacing))
                                                 : 1;
                        for (int i = 1; i <= parts; ++i) {
                            auto const next =
                                vertex(glm::mix(from, to, static_cast<float>(i) / parts));
                            geometry.indices.insert(geometry.indices.end(), {pivot, prev, next});
                            prev = next;
                        }
                        from = to;
                    }
                    return;
                }
                auto const a = vertex(points[0]), b = vertex(points[1]), c = vertex(points[2]),
                           d = vertex(lo);
                geometry.indices.insert(geometry.indices.end(), {a, b, c, a, c, d});
            };
            if (!curved) {
                emit(min, max);
                continue;
            }
            // Tile, page and Brick edges all lie on the same metre lattice.
            float const spacing =
                coarse && !continent.touches_river({min, max}) ? 4.F : slope_spacing;
            for (float v = min.y; v < max.y; v += spacing)
                for (float u = min.x; u < max.x; u += spacing)
                    emit({u, v}, glm::min(max, glm::vec2{u, v} + spacing));
        }
    }
}

std::optional<GroundSample> decoration_ground(Continent const &continent, glm::vec2 point,
                                              float building_margin)
{
    if (continent.geography(point).y > 0)
        return std::nullopt;
    auto const *region = continent.region_at(point);
    auto const sample = continent.exterior(point);
    auto const *place = continent.location_at(point);
    if (!region || (region->type != RegionType::Plain && region->type != RegionType::Forest) ||
        !sample || sample->normal.y < 0.85F || (place && place->type != LocationType::Village))
        return std::nullopt;
    return clear_ground(continent, point, building_margin) ? sample : std::nullopt;
}

// Four staggered strips of ripe and green grain on the inside of Harvest Bend.
// Root each tuft on the field, with short rows and gaps for the irrigation ditches.
void mill_fields(Geometry &geometry, Continent const &continent, GroundBounds chunk)
{
    if (!continent.anchors().contains("MillWheel"))
        return;
    for (int strip = 0; strip < 4; ++strip) {
        auto const origin = glm::vec2{-26.F + strip * 4.55F, 59.5F + float(strip % 2)};
        if (glm::any(glm::lessThan(origin, chunk.min)) ||
            glm::any(glm::greaterThanEqual(origin, chunk.max)))
            continue;
        auto const shade = strip == 1 || strip == 3 ? glm::vec3{0.39F, 0.49F, 0.105F}
                                                    : glm::vec3{0.88F, 0.55F, 0.12F};
        float const length = strip == 0 ? 10.F : 8.F;
        for (int row = 0; row < 8; ++row) {
            glm::vec3 base{origin.x + row * .49F, 0.02F, origin.y};
            geometry.box(base, base + glm::vec3{.38F, .09F, length}, glm::vec3{.19F, .10F, .046F});
            for (float z = 0; z < length; z += .19F) {
                float const r = ground_noise(glm::vec2{base.x, z} * 3.75F, 4096);
                auto root = base + glm::vec3{.12F + .14F * r, .09F, z};
                auto head = root + glm::vec3{.07F, .33F + r * .26F, .04F};
                for (auto edge : {glm::vec3{.13F, 0, 0}, glm::vec3{0, 0, .13F}}) {
                    geometry.triangle(root - edge, root + edge, head, shade * (.55F + .4F * r),
                                      true);
                    geometry.triangle(head - edge * .46F, head + edge * .46F,
                                      head + glm::vec3{.04F, .19F, 0}, shade * 1.17F, true);
                }
            }
        }
        for (int k = 0; k <= 4; ++k) {
            auto const foot = glm::vec3{origin.x - .24F, -.03F, origin.y + length * k / 4.F};
            geometry.box(foot, foot + glm::vec3{.14F, .82F, .14F},
                         color_of(ContinentSurface::Wood));
        }
        for (float h : {.32F, .61F}) {
            auto const rail = glm::vec3{origin.x - .24F, h, origin.y};
            geometry.box(rail, rail + glm::vec3{.1F, .07F, length},
                         color_of(ContinentSurface::Wood));
        }
    }
}

// Generated on the worker. Only the render thread attaches a borrowed Scene placement.
template <class Species> struct ForestPlant {
    glm::vec3 root;
    float yaw, scale;
    Species species;
    scene::Model *placement = nullptr;

    scene::Model instantiate(scene::Model model) const
    {
        auto transform = glm::translate(glm::mat4{1}, root);
        transform = glm::rotate(transform, yaw, glm::vec3{0, 1, 0});
        model.state.world_transform = glm::scale(transform, glm::vec3{scale});
        return model;
    }
};

using ForestTree = ForestPlant<TreeSpecies>;
using GroundPlant = ForestPlant<Understory>;

void wild_landscape(Geometry &geometry, Continent const &continent, GroundBounds chunk,
                    bool distant, std::vector<ForestTree> &trees, int stride = 1)
{
    visit_landscape(
        continent, chunk, chunk, stride, false,
        [&](LandscapeSite const &site, float bank_distance) {
            auto const &[kind, base, normal, a, b, seed, cover, scale, alpine, highland, species] =
                site;
            glm::vec2 const p{base.x, base.z};
            glm::vec3 const up{0, 1, 0};
            // Embedded slabs share the snow mask so protected hollows stay clear.
            if (kind == LandscapeSite::Kind::Rock) {
                if (highland) {
                    if (snow_retention(continent, p, base.y, normal, ground_noise(p / 36.F, 4096),
                                       ground_noise(p / 7.F, 4096)) > .62F)
                        return false;
                }
                else if (bank_distance < -0.75F || (seed < 0.35F && bank_distance > 1))
                    return false;
                auto const n = normal;
                auto const along = glm::normalize(glm::cross(n, glm::vec3{a, 0, 1}));
                auto const across = glm::cross(along, n);
                auto const tint =
                    glm::mix(glm::vec3{0.065F, 0.083F, 0.095F}, glm::vec3{0.21F, 0.19F, 0.15F}, b);
                for (int piece = 0; piece < 3; ++piece) {
                    float const size =
                        (highland ? .68F + 2.6F * a : .24F + .65F * seed) / (1 + piece);
                    auto const origin = base + along * (piece == 0   ? 0.F
                                                        : piece == 1 ? size * 2.F
                                                                     : -size * 3.3F);
                    auto rim = [&](int j, float ring) {
                        float const theta =
                            (j % 7) * 2.F * std::numbers::pi_v<float> / 7.F + 6.F * a;
                        float const r =
                            size * (1.25F - 0.65F * ring + 0.24F * std::sin(theta * 3.F + piece));
                        return origin + along * (r * std::cos(theta)) +
                               across * (r * .72F * std::sin(theta)) +
                               n * size * (-.48F + ring * (.74F + .17F * std::cos(theta + piece)));
                    };
                    for (int j = 0; j < 7; ++j) {
                        auto const left = rim(j, 1), right = rim(j + 1, 1);
                        geometry.triangle(origin + n * (0.42F * size), right, left, tint * 1.15F);
                        geometry.triangle(left, right, rim(j, 0), tint);
                        geometry.triangle(rim(j, 0), right, rim(j + 1, 0), tint * .82F);
                    }
                }
                return false;
            }
            if (kind == LandscapeSite::Kind::Tree) {
                trees.push_back({site.root(), a * 2.F * std::numbers::pi_v<float>, scale, species});
                return false;
            }
            // Sandstone outcrops in the wastes.
            float const height = .6F + b * 2.8F;
            glm::vec3 const shade{.42F, .18F, .08F};
            if (distant) {
                float const r = height * .76F;
                auto const top = base + up * height;
                auto const foot = base - up * .6F;
                auto const x_axis = glm::vec3{r, 0, 0}, z_axis = glm::vec3{0, 0, r};
                geometry.triangle(top, foot + x_axis, foot - z_axis, shade);
                geometry.triangle(top, foot - z_axis, foot - x_axis, shade * .86F);
                geometry.triangle(top, foot - x_axis, foot + z_axis, shade);
                geometry.triangle(top, foot + z_axis, foot + x_axis, shade * .86F);
                return false;
            }
            float const radius = height * .84F;
            auto const center = base + up * height * .28F;
            auto const top = base + up * height * .58F;
            auto const bottom = base - up * height;
            auto rim = [&](int i) {
                float const angle = a * 6.F + (i % 6) * std::numbers::pi_v<float> / 3.F;
                return center +
                       glm::vec3{std::cos(angle), 0.16F * std::sin(3 * angle), std::sin(angle)} *
                           radius;
            };
            for (int i = 0; i < 6; ++i) {
                auto const left = rim(i), right = rim(i + 1);
                geometry.triangle(top, right, left, shade * (0.85F + 0.35F * cover));
                geometry.triangle(bottom, left, right, shade * 0.58F);
            }
            return false;
        });
}

void roadside_details(Geometry &geometry, Continent const &continent, GroundBounds chunk)
{
    auto const roads = nearby_roads(continent, chunk, 7.F);
    for (auto const *candidate : roads) {
        auto const &road = *candidate;
        for (std::size_t segment = 1; segment < road.points.size(); ++segment) {
            auto const start = road.points[segment - 1];
            auto const end = road.points[segment];
            constexpr float verge_width = 7.0F;
            float const margin = road.width * 0.5F + verge_width;
            if (glm::any(glm::lessThan(glm::max(start, end) + margin, chunk.min)) ||
                glm::any(glm::greaterThan(glm::min(start, end) - margin, chunk.max)))
                continue;
            auto const direction = glm::normalize(end - start);
            glm::vec2 const side_direction{-direction.y, direction.x};
            int const count = static_cast<int>(std::ceil(glm::distance(start, end) / 1.4F));
            for (int step = 0; step < count; ++step) {
                auto const center = glm::mix(start, end, (step + 0.5F) / count);
                for (float side : {-1.0F, 1.0F}) {
                    auto const seed = center + side_direction * (side * 17.0F);
                    float const scatter = ground_noise(seed * 3.17F, 4096);
                    float const variation = ground_noise(seed * 7.31F, 4096);
                    bool const stone = variation < 0.3F;
                    if (!stone || step % 2 != 0)
                        continue;
                    float const offset = 1.5F + scatter * 4.0F;
                    auto const point = center + direction * ((scatter - 0.5F) * 1.8F) +
                                       side_direction * side * (road.width * 0.5F + offset);
                    if (glm::any(glm::lessThan(point, chunk.min)) ||
                        glm::any(glm::greaterThanEqual(point, chunk.max)))
                        continue;
                    auto const sample = decoration_ground(continent, point, 0.6F);
                    if (!sample || std::ranges::any_of(roads, [&](auto const &r) {
                            return road_distance(*r, point) < r->width * 0.5F + 0.9F;
                        }))
                        continue;
                    glm::vec3 const base{point.x, sample->height - 0.025F, point.y};
                    if (stone) {
                        // A partly buried, asymmetric six-sided stone; no extra collider.
                        float const radius = 0.07F + scatter * 0.15F;
                        float const height = radius * (0.35F + variation);
                        glm::vec3 const top = base + glm::vec3{radius * 0.15F, height, 0};
                        glm::vec3 const bottom = base - glm::vec3{0, 0.06F, 0};
                        for (int face = 0; face < 6; ++face) {
                            float const a = (face / 6.0F + scatter) * 2 * std::numbers::pi_v<float>;
                            float const b =
                                ((face + 1) / 6.0F + scatter) * 2 * std::numbers::pi_v<float>;
                            auto lower = [&](float angle) {
                                return base + glm::vec3{std::cos(angle) * radius, height * 0.2F,
                                                        std::sin(angle) * radius * 0.75F};
                            };
                            auto upper = [&](float angle) {
                                return base +
                                       glm::vec3{std::cos(angle) * radius * 0.58F,
                                                 height *
                                                     (0.72F + 0.12F * std::sin(angle + scatter)),
                                                 std::sin(angle) * radius * 0.48F};
                            };
                            auto const color = glm::mix(glm::vec3{0.21F, 0.23F, 0.20F},
                                                        glm::vec3{0.42F, 0.36F, 0.27F}, scatter);
                            geometry.triangle(top, upper(b), upper(a), color);
                            geometry.triangle(lower(a), upper(a), upper(b), color);
                            geometry.triangle(lower(a), upper(b), lower(b), color);
                            geometry.triangle(bottom, lower(a), lower(b), color * 0.8F);
                        }
                    }
                }
            }
        }
    }
}

void ground_grass(std::array<Geometry, 8> &grass, Continent const &continent, GroundBounds chunk,
                  bool streamed)
{
    constexpr float verge_width = 10.0F;
    auto const roads = nearby_roads(continent, chunk, verge_width);
    // Use a broad grid across all natural ground and retain fine sampling by roads.
    auto emit = [&](glm::vec2 point, glm::vec2 cell, float random, float variation,
                    float edge_distance, int blade_count) {
        // The same world-space fields drive coverage and colour across page boundaries.
        float const meadow = ground_noise(point / 36.F, 4096);
        float const patch = ground_noise(point / 2.6F + glm::vec2{91, 27}, 4096);
        float const detail = ground_noise(point * 1.7F, 4096);
        float const growth = glm::smoothstep(0.23F, 0.76F, 0.68F * patch + 0.32F * detail);
        if (ground_noise(cell + glm::vec2{133, 311}, 4096) >
            glm::mix(0.09F, 0.42F, 1.F - meadow) + 0.72F * growth)
            return;
        auto const sample = decoration_ground(continent, point, 0.4F);
        if (!sample)
            return;
        int const group =
            std::min(7, static_cast<int>(ground_noise(cell + glm::vec2{317, 691}, 4096) * 8.0F));
        auto &tuft = grass[group];
        bool const edge = edge_distance < 0.65F;
        glm::vec3 const base{point.x, sample->height - 0.025F, point.y};
        float const dry = glm::smoothstep(
            0.28F, 0.78F, 0.47F * meadow + 0.33F * (1.F - growth) + 0.20F * variation);
        auto const leaf =
            glm::mix(glm::vec3{0.115F, 0.255F, 0.046F}, glm::vec3{0.44F, 0.365F, 0.103F}, dry);
        float const sweep = ground_noise(point / 4.F, 4096) * 2 * std::numbers::pi_v<float>;
        glm::vec3 const drift{std::cos(sweep), 0, std::sin(sweep)};
        int const count = 2 + static_cast<int>(blade_count * (0.35F + growth * 0.8F));
        for (int blade = 0; blade < count; ++blade) {
            auto const seed = cell + glm::vec2{blade * 3.1F, blade * 7.7F};
            float const shape = ground_noise(seed + glm::vec2{63, 19}, 4096);
            float const tone = ground_noise(seed + glm::vec2{17, 113}, 4096);
            float const angle =
                (blade * 0.382F + random + shape * 0.15F) * 2 * std::numbers::pi_v<float>;
            glm::vec3 const radial{std::cos(angle), 0, std::sin(angle)};
            glm::vec3 const across{-radial.z, 0, radial.x};
            float const spread = std::sqrt((blade + 0.5F) / count);
            float const height = (edge ? 0.16F : 0.21F + 0.25F * growth) * (0.62F + 0.55F * shape) *
                                 (1.15F - 0.35F * spread);
            auto root = base + radial * (spread * (0.08F + variation * 0.10F));
            root.y -= glm::dot(root - base, sample->normal) / sample->normal.y;
            auto const lean = radial * (0.14F + spread * 0.61F) + drift * 0.27F;
            auto const middle = root + height * (glm::vec3{0, 0.60F, 0} + lean * 0.23F);
            auto const tip = root + height * (glm::vec3{0, 1, 0} + lean);
            auto const width = across * (0.012F + 0.012F * tone);
            auto const color = leaf * (0.78F + 0.42F * tone);
            auto const normal = glm::normalize(sample->normal + radial * 0.64F);
            auto const first = static_cast<std::uint32_t>(tuft.vertices.size());
            auto add = [&](glm::vec3 p, glm::vec3 tint) {
                tuft.vertices.push_back({p - tuft.origin, normal, tint, {0, 0}});
            };
            add(root - width, color * 0.38F);
            add(root + width, color * 0.38F);
            add(middle + width * 0.64F, color);
            add(middle - width * 0.64F, color);
            add(tip, color * glm::vec3{1.95F, 1.66F, 1.20F});
            // Both faces share upward foliage normals and the same continuous colour gradient.
            for (auto i : {0U, 1U, 2U, 0U, 2U, 3U, 3U, 2U, 4U, 2U, 1U, 0U, 3U, 2U, 0U, 4U, 2U, 3U})
                tuft.indices.push_back(first + i);
            if (blade == 0 && !edge && variation < 0.17F &&
                ground_noise(point / 3.F, 4096) > 0.59F) {
                auto const petals = meadow < 0.45F ? glm::vec3{0.52F, 0.32F, 0.86F}
                                                   : glm::vec3{0.98F, 0.88F, 0.59F};
                for (int i = 0; i < 5; ++i) {
                    float const theta = i * (2.F * std::numbers::pi_v<float> / 5.F);
                    glm::vec3 const radial{std::cos(theta), 0, std::sin(theta)};
                    auto const rim = tip + radial * 0.055F + glm::vec3{0, 0.025F, 0};
                    auto const side = glm::vec3{-radial.z, 0, radial.x} * 0.027F;
                    tuft.triangle(tip, rim + side, rim - side, petals, true);
                }
            }
        }
    };

    float const broad_spacing = streamed ? 1.65F : 12.F;
    for (int z = static_cast<int>(std::floor(chunk.min.y / broad_spacing));
         z < std::ceil(chunk.max.y / broad_spacing); ++z)
        for (int x = static_cast<int>(std::floor(chunk.min.x / broad_spacing));
             x < std::ceil(chunk.max.x / broad_spacing); ++x) {
            glm::vec2 const cell{static_cast<float>(x), static_cast<float>(z)};
            float const random = ground_noise(cell, 4096);
            float const variation = ground_noise(cell + glm::vec2{71, 197}, 4096);
            glm::vec2 const point =
                (cell + glm::vec2{0.04F + random * 0.92F, 0.04F + variation * 0.92F}) *
                broad_spacing;
            if (glm::any(glm::lessThan(point, chunk.min)) ||
                glm::any(glm::greaterThanEqual(point, chunk.max)) ||
                ground_noise(point / 4.0F, 4096) < 0.25F)
                continue;
            float edge_distance = std::numeric_limits<float>::max();
            for (auto const *road : roads)
                edge_distance =
                    std::min(edge_distance, road_distance(*road, point) - road->width * 0.5F);
            if (edge_distance <= 10.0F)
                continue;
            emit(point, cell, random, variation, edge_distance, 3);
        }

    float const spacing = streamed ? 0.32F : 0.6F;
    std::set<std::pair<int, int>> cells;
    for (auto const *candidate : roads) {
        auto const &road = *candidate;
        float const margin = road.width * 0.5F + verge_width;
        for (std::size_t i = 1; i < road.points.size(); ++i) {
            auto const lo =
                glm::max(chunk.min, glm::min(road.points[i - 1], road.points[i]) - margin);
            auto const hi =
                glm::min(chunk.max, glm::max(road.points[i - 1], road.points[i]) + margin);
            for (int z = static_cast<int>(std::floor(lo.y / spacing));
                 z < std::ceil(hi.y / spacing); ++z)
                for (int x = static_cast<int>(std::floor(lo.x / spacing));
                     x < std::ceil(hi.x / spacing); ++x)
                    cells.emplace(x, z);
        }
    }
    for (auto const [x, z] : cells) {
        glm::vec2 const cell{static_cast<float>(x), static_cast<float>(z)};
        float const random = ground_noise(cell, 4096);
        float const variation = ground_noise(cell + glm::vec2{71, 197}, 4096);
        glm::vec2 const point =
            (cell + glm::vec2{0.04F + random * 0.92F, 0.04F + variation * 0.92F}) * spacing;
        if (glm::any(glm::lessThan(point, chunk.min)) ||
            glm::any(glm::greaterThanEqual(point, chunk.max)))
            continue;
        float edge_distance = std::numeric_limits<float>::max();
        for (auto const *road : roads)
            edge_distance =
                std::min(edge_distance, road_distance(*road, point) - road->width * 0.5F);
        if (edge_distance < -0.35F || edge_distance > verge_width ||
            random > glm::clamp((verge_width - edge_distance) / 3.0F, 0.0F, 1.0F) ||
            ground_noise(point / 4.0F, 4096) < 0.25F)
            continue;
        emit(point, cell, random, variation, edge_distance, 7);
    }
}

// These static assets use a single mesh in root space with baked vertex colours.
void append_tree(Geometry &g, ForestTree const &tree, scene::ModelDefinition::Source const &source,
                 int stride)
{
    auto const first = static_cast<std::uint32_t>(g.vertices.size());
    auto const rotate = glm::mat3{glm::rotate(glm::mat4{1}, tree.yaw, glm::vec3{0, 1, 0})};
    auto const scale = glm::vec3{stride, 1, stride} * tree.scale;
    for (auto v : source.vertices(0)) {
        v.position = (tree.root - g.origin) + rotate * (v.position * scale);
        v.normal = glm::normalize(rotate * (v.normal / scale));
        g.vertices.push_back(v);
    }
    for (auto index : source.indices(0))
        g.indices.push_back(first + index);
}

void ground_understory(std::vector<GroundPlant> &plants, Continent const &continent,
                       GroundBounds bounds)
{
    visit_understory(continent, bounds,
                     [&](Understory kind, glm::vec3 root, float yaw, float scale) {
                         plants.push_back({root, yaw, scale, kind});
                     });
}

constexpr float forest_range = 3000, settlement_range = 5000;

void gable(Geometry &buildings, ContinentBlock const &block, bool detail)
{
    auto const size = block.max - block.min;
    bool const ridge_x = block.shape == BlockShape::GableX;
    auto const base = ridge_x ? block.min : glm::vec3{block.min.x, block.min.y, block.max.z};
    auto const across = ridge_x ? glm::vec3{0, 0, size.z} : glm::vec3{size.x, 0, 0};
    auto const along = ridge_x ? glm::vec3{size.x, 0, 0} : glm::vec3{0, 0, -size.z};
    auto const peak = across * 0.5F + glm::vec3{0, size.y, 0};
    auto color = color_of(block.surface);
    if (block.surface == ContinentSurface::Roof) {
        float const tint = ground_noise(glm::vec2{block.min.x, block.min.z} / 13.F, 4096);
        color = tint < 0.38F ? glm::vec3{0.085F, 0.135F, 0.16F} : color * (0.58F + 0.65F * tint);
        if (detail) {
            auto const trim = color_of(ContinentSurface::Wood);
            // The exposed truss follows the pitch on both ends of the roof.
            if (size.y > 2.F) {
                auto const depth = glm::normalize(along) * 0.06F;
                for (auto const end : {base - depth, base + along + depth}) {
                    for (float fraction : {0.25F, 0.5F, 0.75F}) {
                        auto const foot = end + across * fraction;
                        float const h = size.y * (1.F - std::abs(2.F * fraction - 1.F));
                        buildings.box(foot - glm::vec3{0.11F, 0, 0.11F},
                                      foot + glm::vec3{0.11F, h, 0.11F}, trim);
                    }
                }
            }
            auto const ridge = base + peak;
            buildings.box(glm::min(ridge, ridge + along) - glm::vec3{0.14F, 0.1F, 0.14F},
                          glm::max(ridge, ridge + along) + glm::vec3{0.14F, 0.13F, 0.14F}, trim);
            for (auto const edge : {base, base + across})
                buildings.box(glm::min(edge, edge + along) - glm::vec3{0.08F, 0.16F, 0.08F},
                              glm::max(edge, edge + along) + glm::vec3{0.08F, 0.04F, 0.08F}, trim);
        }
    }
    buildings.quad(base, peak, along, color);
    buildings.quad(base + peak, across - peak, along, color);
    auto const gable =
        block.surface == ContinentSurface::Roof ? color_of(ContinentSurface::Plaster) : color;
    buildings.triangle(base + along, base + along + peak, base + along + across, gable);
    buildings.triangle(base + across, base + peak, base, gable);
    buildings.quad(base + along, across, -along, color);
}

// Inlaid faces share the static scenery mesh with the collidable timber panel.
void shop_sign(Geometry &mesh, ShopSign const &sign)
{
    bool const grain = sign.goods == ShopSign::Goods::Grain;
    glm::vec3 const brass{.78F, .42F, .095F}, light{1, .78F, .31F}, iron{.09F, .10F, .11F};
    auto const paint = grain ? glm::vec3{.026F, .16F, .115F} : glm::vec3{.035F, .072F, .15F};
    auto const base = sign.base;
    mesh.box(base + glm::vec3{-.93F, ShopSign::top, -.14F},
             base + glm::vec3{.93F, ShopSign::top + .08F, .14F}, color_of(ContinentSurface::Wood));
    for (float x : {-.75F, .75F}) {
        mesh.box(base + glm::vec3{x - .12F, 0, -.12F}, base + glm::vec3{x + .12F, .24F, .12F},
                 color_of(ContinentSurface::Stone));
        mesh.box(base + glm::vec3{x - .084F, .24F, -.09F}, base + glm::vec3{x + .084F, .3F, .09F},
                 iron);
    }
    for (float face : {-1.F, 1.F}) {
        auto point = [&](float x, float y, float z = .10F) {
            return base + glm::vec3{x * face, y, z * face};
        };
        auto plate = [&](float x, float y, float w, float h, float z, glm::vec3 color) {
            mesh.quad(point(x, y, z), {face * w, 0, 0}, {0, h, 0}, color);
        };
        constexpr float height = ShopSign::top - ShopSign::bottom;
        plate(-.8F, ShopSign::bottom + .06F, 1.6F, height - .12F, .082F, brass);
        plate(-.78F, ShopSign::bottom + .08F, 1.56F, height - .16F, .085F, paint);
        plate(-.7F, 1.748F, 1.4F, .012F, .09F, brass);
        for (float x : {-.726F, .726F})
            for (float y : {ShopSign::bottom + .14F, ShopSign::top - .14F})
                mesh.ellipsoid(point(x, y, .087F), {.022F, .022F, .012F}, light);
        if (grain) {
            plate(-.493F, 1.8F, .022F, .32F, .096F, brass);
            for (float side : {-1.F, 1.F})
                for (int i = 0; i < 4; ++i) {
                    float const y = 1.83F + i * .067F;
                    auto a = point(-.48F, y), b = point(-.48F + .09F * side, y + .024F);
                    auto tip = point(-.48F + .14F * side, y + .096F),
                         c = point(-.48F + .058F * side, y + .07F);
                    mesh.triangle(a, b, tip, brass, true);
                    mesh.triangle(a, tip, c, light, true);
                }
            mesh.triangle(point(-.524F, 2.13F), point(-.436F, 2.13F), point(-.48F, 2.22F), light);
        }
        else {
            // A steel blade set over a red heater shield.
            glm::vec3 const red{.52F, .055F, .028F}, steel{.79F, .87F, .93F};
            plate(-.65F, 1.93F, .34F, .165F, .092F, red);
            mesh.triangle(point(-.65F, 1.93F, .092F), point(-.48F, 1.8F, .092F),
                          point(-.31F, 1.93F, .092F), red);
            plate(-.515F, 1.93F, .07F, .22F, .098F, steel);
            mesh.triangle(point(-.515F, 2.15F), point(-.445F, 2.15F), point(-.48F, 2.23F), steel);
            plate(-.50F, 1.835F, .04F, .09F, .098F, brass);
            plate(-.61F, 1.909F, .26F, .035F, .1F, light);
            mesh.ellipsoid(point(-.48F, 1.844F), {.035F, .03F, .018F}, light);
        }
    }
}

// A tower keeps its complete roof and wall model out to the landmark range.
bool landmark(Foundation const &f)
{
    return f.appearance.eaves - f.bottom >= 15.F || f.appearance.model == "watchtower";
}

bool has_model(Continent const &continent, ContinentBlock const &block)
{
    return block.model != BlockModel::None ||
           (block.building &&
            !continent.foundations()[block.building - 1].appearance.model.empty());
}

std::map<std::uint32_t, Geometry> scenery(Continent const &continent, GroundBounds chunk,
                                          bool distant, std::vector<ForestTree> &trees,
                                          bool use_models)
{
    auto const x = chunk.min.x, z = chunk.min.y;
    std::map<std::uint32_t, Geometry> groups;
    groups[0].origin = {x, 0, z};
    for (auto index : continent.chunk_at(chunk.min).blocks) {
        auto const &block = continent.blocks()[index];
        if (distant && block.shape != BlockShape::TreeTrunk && block.max.y - block.min.y < .6F)
            continue;
        if (use_models && has_model(continent, block))
            continue;
        glm::vec3 const min{std::max(block.min.x, chunk.min.x), block.min.y,
                            std::max(block.min.z, chunk.min.y)};
        glm::vec3 const max{std::min(block.max.x, chunk.max.x), block.max.y,
                            std::min(block.max.z, chunk.max.y)};
        if (min.x >= max.x || min.z >= max.z)
            continue;
        auto &buildings = groups[block.building];
        buildings.origin = {x, 0, z};
        if (block.shape != BlockShape::Box) {
            // Emit each shaped object once from its owning chunk, preserving the
            // complete outline across chunk boundaries.
            if (block.min.x < chunk.min.x || block.min.x >= chunk.max.x ||
                block.min.z < chunk.min.y || block.min.z >= chunk.max.y)
                continue;
            if (block.shape == BlockShape::TreeCrown)
                continue;
            if (block.shape == BlockShape::TreeTrunk) {
                auto const root = trunk_position(block);
                trees.push_back({root, trunk_yaw(root), 1.F, TreeSpecies::Oak});
                continue;
            }
            if (block.shape >= BlockShape::CylinderX) {
                int const axis = block.shape == BlockShape::CylinderX   ? 0
                                 : block.shape == BlockShape::CylinderY ? 1
                                                                        : 2;
                int const u_axis = (axis + 1) % 3;
                int const v_axis = (axis + 2) % 3;
                auto const center = (block.min + block.max) * 0.5F;
                auto const radius = (block.max - block.min) * 0.5F;
                auto const color = color_of(block.surface);
                constexpr int sides = 12;
                auto point = [&](int side, float height, float breadth) {
                    float const angle =
                        static_cast<float>(side) * 2 * std::numbers::pi_v<float> / sides;
                    auto position = center;
                    position[axis] += height * radius[axis];
                    position[u_axis] += std::cos(angle) * radius[u_axis] * breadth;
                    position[v_axis] += std::sin(angle) * radius[v_axis] * breadth;
                    return position;
                };
                for (int side = 0; side < sides; ++side) {
                    // Four rings give barrels a bowed stave profile; thin axial
                    // bounds produce wheels, and long bounds produce stacked logs.
                    constexpr std::array heights{-1.0F, -0.7F, 0.7F, 1.0F};
                    constexpr std::array breadths{0.87F, 1.0F, 1.0F, 0.87F};
                    for (std::size_t ring = 1; ring < heights.size(); ++ring) {
                        auto const a = point(side, heights[ring - 1], breadths[ring - 1]);
                        auto const b = point(side + 1, heights[ring - 1], breadths[ring - 1]);
                        auto const c = point(side + 1, heights[ring], breadths[ring]);
                        auto const d = point(side, heights[ring], breadths[ring]);
                        auto const shade = color * (side % 2 == 0 ? 1.0F : 0.78F);
                        buildings.triangle(a, b, c, shade);
                        buildings.triangle(a, c, d, shade);
                    }
                    auto bottom = center;
                    bottom[axis] = block.min[axis];
                    auto top = center;
                    top[axis] = block.max[axis];
                    buildings.triangle(bottom, point(side + 1, -1, 0.87F), point(side, -1, 0.87F),
                                       color);
                    buildings.triangle(top, point(side, 1, 0.87F), point(side + 1, 1, 0.87F),
                                       color);
                }
                continue;
            }
            gable(buildings, block, !distant);
        }
        else if (min.x < max.x && min.z < max.z)
            buildings.box(min, max, color_of(block.surface));
    }

    wild_landscape(groups[0], continent, chunk, distant, trees);
    if (!distant) {
        for (auto const &[_, sign] : continent.shop_signs()) {
            glm::vec2 const at{sign.base.x, sign.base.z};
            if (glm::all(glm::greaterThanEqual(at, chunk.min)) &&
                glm::all(glm::lessThan(at, chunk.max)))
                shop_sign(groups[0], sign);
        }
        mill_fields(groups[0], continent, chunk);
        roadside_details(groups[0], continent, chunk);
    }
    return groups;
}

// Only merge geometry without an authored model, clipped at the same seams as scenery().
std::pair<Geometry, Geometry> settlement_meshes(Continent const &continent, Terrain const &terrain,
                                                GroundBounds bounds, bool include_houses,
                                                bool use_models)
{
    Geometry houses{.origin = {bounds.min.x, 0, bounds.min.y}, .vertices = {}, .indices = {}};
    Geometry landmarks = houses;
    auto const step = continent.chunk_size();
    for (float z = bounds.min.y; z < bounds.max.y; z += step)
        for (float x = bounds.min.x; x < bounds.max.x; x += step) {
            auto const &cell = continent.chunk_at({x, z});
            for (auto index : cell.blocks) {
                auto const &b = continent.blocks()[index];
                if ((use_models && has_model(continent, b)) ||
                    (b.building && terrain.collapsed(b.building)))
                    continue;
                auto const size = b.max - b.min;
                if (size.y < 2 || std::min(size.x, size.z) < .2F ||
                    b.shape == BlockShape::TreeTrunk || b.shape == BlockShape::TreeCrown)
                    continue;
                bool const tall =
                    size.y >= 6 || (b.surface == ContinentSurface::Roof && b.min.y >= 12);
                if (!tall && !include_houses)
                    continue;
                auto &g = tall ? landmarks : houses;
                if (b.shape == BlockShape::GableX || b.shape == BlockShape::GableZ) {
                    if (b.min.x < x || b.min.x >= x + step || b.min.z < z || b.min.z >= z + step)
                        continue;
                    gable(g, b, false);
                }
                else {
                    auto lo = glm::max(b.min, glm::vec3{x, b.min.y, z});
                    auto hi = glm::min(b.max, glm::vec3{x + step, b.max.y, z + step});
                    if (lo.x < hi.x && lo.z < hi.z)
                        g.box(lo, hi, color_of(b.surface));
                }
            }
        }
    return {std::move(houses), std::move(landmarks)};
}

std::vector<GroundBounds> ground_pages(Continent const &continent, GroundBounds chunk)
{
    std::vector<GroundBounds> pages;
    bool const paved = std::ranges::any_of(continent.patches(), [&](auto const &patch) {
        return glm::all(glm::greaterThan(patch.bounds.max, chunk.min)) &&
               glm::all(glm::lessThan(patch.bounds.min, chunk.max));
    });
    bool const relief = touches_relief(continent, chunk);
    float const page = paved ? 32.F : relief ? 64.F : continent.chunk_size();
    // A river uses the full volumetric mesh. Isolate its banks so
    // editing a nearby road does not also remesh the whole channel.
    auto add_page = [&](this auto const &self, glm::vec2 origin, float side) -> void {
        GroundBounds const bounds{origin, glm::min(origin + side, chunk.max)};
        if (side > 8 && continent.touches_river(bounds)) {
            for (int i = 0; i < 4; ++i) {
                auto const child = origin + glm::vec2(i & 1, i >> 1) * (side * 0.5F);
                if (glm::all(glm::lessThan(child, bounds.max)))
                    self(child, side * 0.5F);
            }
            return;
        }
        pages.push_back(bounds);
    };
    for (float gz = chunk.min.y; gz < chunk.max.y; gz += page)
        for (float gx = chunk.min.x; gx < chunk.max.x; gx += page)
            add_page({gx, gz}, page);
    return pages;
}

struct SurfaceArea {
    std::vector<glm::ivec3> active;
    std::set<std::pair<int, int>> detailed;

    // The extra column on each side determines whether a page boundary needs
    // stitching. Only the requested pages sample river elevations and tunnel spans.
    SurfaceArea(Continent const &continent, GroundBounds bounds, std::span<glm::ivec3 const> edits)
    {
        auto const first = glm::ivec2(glm::floor(bounds.min / terrain_side)) - 1;
        auto const last = glm::ivec2(glm::ceil(bounds.max / terrain_side));
        for (auto c : edits) {
            auto const cell = glm::ivec2(c.x, c.z) / Terrain::brick_cells;
            if (glm::all(glm::greaterThanEqual(cell, first)) &&
                glm::all(glm::lessThanEqual(cell, last)))
                active.push_back(c);
        }
        for (auto const &r : continent.rivers()) {
            auto const lo =
                glm::ivec2(glm::floor((glm::min(r.from, r.to) - r.radius) / terrain_side));
            auto const hi =
                glm::ivec2(glm::floor((glm::max(r.from, r.to) + r.radius) / terrain_side));
            for (int x = std::max(lo.x, first.x); x <= std::min(hi.x, last.x); ++x)
                for (int z = std::max(lo.y, first.y); z <= std::min(hi.y, last.y); ++z) {
                    // A narrow gully can cross a brick without touching its
                    // corners. Cover every exterior level it crosses, not just y=0.
                    glm::ivec2 const base = glm::ivec2{x, z} * Terrain::brick_cells;
                    float low = std::numeric_limits<float>::max(), high = -low;
                    for (int u = 0; u <= Terrain::brick_cells; ++u)
                        for (int v = 0; v <= Terrain::brick_cells; ++v) {
                            float const y = Terrain::relief(
                                continent, glm::vec2(base + glm::ivec2{u, v}) * Terrain::spacing);
                            low = std::min(low, y);
                            high = std::max(high, y);
                        }
                    for (int y = int(std::floor((low - Terrain::spacing) / terrain_side));
                         y <= int(std::floor(high / terrain_side)); ++y)
                        active.push_back(glm::ivec3(x, y, z) * Terrain::brick_cells);
                }
        }
        for (auto const &t : continent.tunnels()) {
            float const margin = t.radius + Terrain::tunnel_blend + Terrain::spacing;
            auto const lo =
                glm::ivec3(glm::floor((glm::min(t.from, t.to) - margin) / terrain_side));
            auto const hi =
                glm::ivec3(glm::floor((glm::max(t.from, t.to) + margin) / terrain_side));
            for (int x = std::max(lo.x, first.x); x <= std::min(hi.x, last.x); ++x)
                for (int z = std::max(lo.z, first.y); z <= std::min(hi.z, last.y); ++z)
                    for (int y = lo.y; y <= hi.y; ++y) {
                        active.push_back(glm::ivec3(x, y, z) * Terrain::brick_cells);
                    }
        }

        for (auto p : active)
            detailed.emplace(p.x / Terrain::brick_cells, p.z / Terrain::brick_cells);
    }
};

bool contains_brick(GroundBounds batch, glm::ivec3 c)
{
    glm::vec2 const origin = glm::vec2(c.x, c.z) * Terrain::spacing;
    return glm::all(glm::greaterThanEqual(origin, batch.min)) &&
           glm::all(glm::lessThan(origin, batch.max));
}

Geometry detailed_ground(Continent const &continent, Terrain const &terrain, GroundBounds batch,
                         std::span<glm::ivec3 const> edits)
{
    SurfaceArea const area{continent, batch, edits};
    Columns columns;
    for (auto c : area.active)
        if (contains_brick(batch, c)) {
            auto const cell = c / Terrain::brick_cells;
            columns[{cell.x, cell.z}].insert(cell.y);
        }
    Geometry geometry{.origin = {batch.min.x, 0, batch.min.y}, .vertices = {}, .indices = {}};
    GroundPaint const paint{continent, {batch.min, batch.max}};
    ground(geometry, continent, {batch.min, batch.max}, paint, columns);
    std::unordered_map<glm::vec3, std::uint32_t> shared;
    for (auto &[key, levels] : columns) {
        glm::vec2 const base = glm::vec2(key.first, key.second) * terrain_side;
        // Include the exterior in this column, even for deep edits.
        for (int corner = 0; corner < 4; ++corner) {
            auto const p = base + glm::vec2(corner & 1, corner >> 1) * terrain_side;
            auto const sample = continent.exterior(p);
            if (!sample)
                continue;
            levels.insert(
                static_cast<int>(std::floor((sample->height - Terrain::spacing) / terrain_side)));
            levels.insert(static_cast<int>(std::floor(sample->height / terrain_side)));
        }
        auto const *region = continent.region_at(base + terrain_side * 0.5F);
        if (!region)
            continue;

        // The outermost column shares an unedited edge with the coarser
        // slope. Keep all intermediate edge vertices on that same segment.
        auto stitch = [&](glm::vec3 p) {
            glm::vec2 const point{p.x, p.z};
            for (int axis = 0; axis < 2; ++axis) {
                int const side = point[axis] == base[axis]                  ? -1
                                 : point[axis] == base[axis] + terrain_side ? 1
                                                                            : 0;
                if (!side || area.detailed.contains({key.first + (axis == 0 ? side : 0),
                                                     key.second + (axis == 1 ? side : 0)}))
                    continue;
                auto lo = point;
                lo[1 - axis] = std::floor(point[1 - axis] / slope_spacing) * slope_spacing;
                auto hi = lo;
                hi[1 - axis] += slope_spacing;
                p.y = glm::mix(Terrain::relief(continent, lo), Terrain::relief(continent, hi),
                               (point[1 - axis] - lo[1 - axis]) / slope_spacing);
                break;
            }
            return p;
        };
        for (int level : levels) {
            auto const first_cell = glm::ivec3(key.first, level, key.second) * Terrain::brick_cells;
            for (auto const &[a, b, c] :
                 terrain.surface_cells(continent, first_cell, first_cell + Terrain::brick_cells)) {
                for (auto p : {a, b, c}) {
                    auto [entry, inserted] =
                        shared.try_emplace(p, static_cast<std::uint32_t>(geometry.vertices.size()));
                    geometry.indices.push_back(entry->second);
                    if (!inserted)
                        continue;
                    auto const smooth = terrain.surface_normal(continent, p);
                    auto const point = glm::vec2(p.x, p.z);
                    float const depth = Terrain::relief(continent, point) - p.y;
                    auto finish = paint(point, p.y, smooth, region->type);
                    finish.color = glm::mix(finish.color, glm::vec3(0.33F, 0.29F, 0.23F),
                                            glm::smoothstep(0.F, 0.5F, depth));
                    float const displaced = glm::smoothstep(0.F, 0.5F, std::abs(depth));
                    if (displaced > 0) {
                        // Read the exposed material one grid step inside the edited surface.
                        glm::ivec3 const inside{glm::round(p / Terrain::spacing - smooth)};
                        auto const material = terrain.sample(continent, inside).material;
                        finish.soil = glm::mix(
                            finish.soil, material == TerrainMaterial::Soil ? 1.F : 0.F, displaced);
                        finish.paving *= 1.F - displaced;
                    }
                    geometry.terrain_vertex(stitch(p), smooth, finish);
                }
            }
        }
    }
    return geometry;
}

struct StreamMesh {
    std::unique_ptr<scene::GpuModel> asset;
    scene::Model *placement = nullptr;
};

struct StreamPage {
    GroundBounds bounds;
    bool detail;
    StreamMesh ground;
    std::array<StreamMesh, 8> grass{};
    std::vector<GroundPlant> understory{};

    void update_understory(scene::Scene &scene, ForestModels const &forest, glm::vec2 focus)
    {
        // Keep one GPU mesh per species even on flat, chunk-sized ground pages.
        constexpr float range = 80.F;
        for (auto &plant : understory) {
            auto const d = glm::distance(focus, glm::vec2{plant.root.x, plant.root.z});
            if (!plant.placement && d <= range)
                plant.placement =
                    scene.add_model(plant.instantiate(forest.understory.at(plant.species)));
            else if (plant.placement && d > range * 1.05F) {
                scene.remove_model(plant.placement);
                plant.placement = nullptr;
            }
        }
    }
};

struct Grove {
    glm::vec2 center;
    std::vector<ForestTree> trees;
    StreamMesh crowns{};
};

struct StreamChunk {
    std::vector<Grove> groves;
    StreamMesh houses, landmarks;
    std::vector<StreamPage> pages;
    std::map<std::uint32_t, StreamMesh> scenery;
};

struct PageChange {
    TerrainNode node;
    std::size_t index;
    StreamPage page;
};

// The worker owns the recording pool. Only the render thread submits to the queue.
// Once submitted, the batch retains staging and the assets replaced in the scene.
struct PageUpload {
    UploadCommands transfer;
    std::optional<glm::ivec2> focus;
    std::map<TerrainNode, StreamChunk> chunks;
    std::vector<TerrainNode> remove;
    std::vector<PageChange> changes;

    explicit PageUpload(Device const &device) : transfer(device) {}
};

} // namespace

struct ContinentView::Stream {
    bool use_models = false;
    std::size_t first_fortification = 0;
    ForestModels forest;
    std::optional<glm::vec3> forest_eye;
    glm::vec3 forest_center{};

    // The same group owns the near instances and the replacement mesh.
    // Switch them together so there is no empty ring at the last tree LOD.
    void update_horizon(scene::Scene &scene, glm::vec3 observer, glm::vec3 eye)
    {
        if (forest_eye && glm::distance(eye, *forest_eye) < 1.F &&
            glm::distance(observer, forest_center) < 1.F)
            return;
        forest_eye = eye;
        forest_center = observer;
        auto const &lods = forest.lods;
        // Streaming follows the point of interest. Zoom only changes mesh detail,
        // so a high oblique camera still sees the forest around its target.
        glm::vec2 const focus{observer.x, observer.z};
        for (auto &[node, chunk] : resident) {
            if (!node.span)
                for (auto &page : chunk.pages)
                    page.update_understory(scene, forest, focus);
            for (auto *mesh : {&chunk.houses, &chunk.landmarks}) {
                if (!mesh->placement)
                    continue;
                auto const &bounds = mesh->asset->meshes().front().bounds();
                auto const origin = chunk.pages.front().bounds.min;
                auto const center = (bounds[0] + bounds[1]) * .5F;
                mesh->placement->state.visible =
                    glm::distance(focus, origin + glm::vec2{center.x, center.z}) <=
                    (mesh == &chunk.houses ? settlement_range : landmark_range);
            }
            for (auto &grove : chunk.groves) {
                float const d = glm::distance(focus, grove.center);
                bool const individual =
                    !grove.trees.empty() &&
                    d <= lods.back().distance * (grove.trees.front().placement ? 1.05F : 1.F);
                if (grove.crowns.placement)
                    grove.crowns.placement->state.visible =
                        !individual && d <= forest_range && (node.span > 1 || !grove.trees.empty());
                if (!individual && (grove.trees.empty() || !grove.trees.front().placement))
                    continue;
                for (auto &tree : grove.trees) {
                    if (!individual) {
                        scene.remove_model(tree.placement);
                        tree.placement = nullptr;
                        continue;
                    }
                    float const distance = glm::distance(eye, tree.root) / tree.scale;
                    // Retain the current mesh within a narrow band on either side
                    // of each transition when the camera rocks back and forth.
                    auto const lod = std::ranges::lower_bound(
                        lods, std::min(distance, lods.back().distance), {}, &ForestLod::distance);
                    if (tree.placement) {
                        if (lod != lods.begin() &&
                            tree.placement->asset == (lod - 1)->models.at(tree.species).asset &&
                            distance < (lod - 1)->distance * 1.08F)
                            continue;
                        if (lod + 1 != lods.end() &&
                            tree.placement->asset == (lod + 1)->models.at(tree.species).asset &&
                            distance > lod->distance * .92F)
                            continue;
                    }
                    if (tree.placement &&
                        tree.placement->asset == lod->models.at(tree.species).asset)
                        continue;
                    if (tree.placement)
                        scene.remove_model(tree.placement);
                    tree.placement =
                        scene.add_model(tree.instantiate(lod->models.at(tree.species)));
                }
            }
        }
    }

    std::set<TerrainNode> dirty_nodes;
    std::optional<glm::ivec2> focus;
    std::optional<glm::ivec2> water_focus;
    std::size_t water_batch = 0;
    std::vector<std::size_t> water_group;
    std::vector<bool> nearby_water;
    std::map<TerrainNode, StreamChunk> resident;
    int density = 4;
    static constexpr int flock_count = 4;
    static constexpr int birds_per_flock = 5;

    enum Species { Sheep, Deer, Goat };

    static constexpr int herd_size = 4;
    static constexpr std::array leg_length{0.48F, 0.79F, 0.58F};
    std::array<std::size_t, 3> herds{};
    std::size_t herd_part_count = 0;
    std::size_t first_wing = 0;
    std::optional<std::size_t> wheel;
    float wheel_angle = 0;
    float flight_time = 0;
    std::optional<glm::vec2> settled;

    std::shared_ptr<std::vector<glm::ivec3> const> edits;
    Terrain source;
    std::future<std::unique_ptr<PageUpload>> job;
    std::unique_ptr<PageUpload> submitted;
};

ContinentView::~ContinentView()
{
    if (stream_ && stream_->submitted)
        (void)device_->raii().waitForFences(*stream_->submitted->transfer.fence, vk::True,
                                            std::numeric_limits<std::uint64_t>::max());
}

ContinentView::ContinentView(Device const &device, GpuTexture const &texture,
                             Continent const &continent, std::optional<glm::vec3> observer,
                             ForestModels forest, BuildingModels models)
    : device_(&device), continent_(&continent),
      material_(MaterialInfo{.parameters = {.metallic_factor = 0.0F, .roughness_factor = 0.8F},
                             .base_color = {.texture = &texture}})
{
    bool const use_models = !models.buildings.empty() || !models.fortifications.empty();
    if (observer) {
        stream_ = std::make_unique<Stream>();
        stream_->forest = std::move(forest);
        stream_->use_models = use_models;
    }
    // Store two independent erosion masks in unused MR channels. The shader
    // samples them at larger world scales than the gravel and soil relief.
    constexpr int size = 512;
    std::array<std::vector<std::uint8_t>, 3> pixels;
    for (auto &map : pixels)
        map.resize(size * size * 4);
    std::vector<float> heights(size * size);
    auto index = [](int x, int y) { return ((y + size) % size) * size + (x + size) % size; };
    auto byte = [](float value) {
        return static_cast<std::uint8_t>(std::lround(glm::clamp(value, 0.F, 1.F) * 255.F));
    };
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            glm::vec2 const uv = glm::vec2{x, y} / float(size);
            auto const grain = ground_noise(uv * 256.F, 256);
            auto const grit = ground_noise(uv * 117.F, 117);
            auto const aggregate = ground_noise(uv * 39.F, 39);
            auto const clods = ground_noise(uv * 13.F, 13);
            auto const wash = ground_noise(uv * 5.F, 5);
            float const soil = 0.37F * clods + 0.31F * aggregate + 0.19F * grit + 0.13F * grain;
            float const cracks =
                1.F -
                glm::smoothstep(0.015F, 0.07F, std::abs(aggregate + 0.18F * (grit - 0.5F) - 0.47F));
            float const value = 0.53F + 0.53F * soil + 0.14F * (grain - 0.5F) - 0.09F * cracks;
            auto const i = index(x, y);
            heights[i] = 0.012F * clods + 0.005F * aggregate + 0.002F * grit + 0.0012F * grain -
                         0.0015F * cracks;
            auto const k = i * 4;
            pixels[0][k] = byte(value);
            pixels[0][k + 1] = byte(value * (0.93F + 0.09F * wash));
            pixels[0][k + 2] = byte(value * (0.82F + 0.19F * wash));
            pixels[0][k + 3] = 255;
            pixels[1][k] = byte(0.6F * wash + 0.25F * clods + 0.15F * aggregate);
            pixels[1][k + 1] = byte(0.71F + 0.26F * soil);
            pixels[1][k + 3] = byte(0.5F * aggregate + 0.3F * grit + 0.2F * grain);
        }
    }
    // Scatter rounded, irregular stone chips into the periodic height field.
    // Wrap splats at the edges so their silhouettes and normals join across tiles.
    std::minstd_rand random{741};
    auto unit = [&] { return static_cast<float>(random()) / static_cast<float>(random.max()); };
    for (int n = 0; n < 1900; ++n) {
        int const cx = static_cast<int>(unit() * size), cy = static_cast<int>(unit() * size);
        float const deposit = pixels[1][index(cx, cy) * 4] / 255.F;
        if (unit() > 0.09F + 0.87F * glm::smoothstep(0.38F, 0.66F, deposit))
            continue;
        float const r = 1.1F + unit() * unit() * 5.5F;
        float const angle = unit() * std::numbers::pi_v<float>;
        glm::vec2 const axis{std::cos(angle), std::sin(angle)};
        float const aspect = 1.1F + unit() * 1.2F;
        float const tone = 0.32F + unit() * 0.66F;
        int const extent = static_cast<int>(std::ceil(r + 1));
        for (int dy = -extent; dy <= extent; ++dy)
            for (int dx = -extent; dx <= extent; ++dx) {
                auto const i = index(cx + dx, cy + dy);
                auto const k = i * 4;
                glm::vec2 const p{dx, dy};
                float const u = glm::dot(p, axis);
                float const v = glm::dot(p, glm::vec2{-axis.y, axis.x}) * aspect;
                float const d =
                    std::sqrt(u * u + v * v) / r + 0.22F * (pixels[1][k + 3] / 255.F - 0.5F);
                if (d >= 1.2F)
                    continue;
                float const edge = 1.F - glm::smoothstep(0.68F, 1.F, d);
                heights[i] += 0.0016F * r * (1.F - glm::smoothstep(0.15F, 1.F, d));
                for (int j = 0; j < 3; ++j)
                    pixels[0][k + j] = byte(glm::mix(
                        pixels[0][k + j] / 255.F * glm::smoothstep(0.4F, 1.2F, d), tone, edge));
                pixels[1][k + 1] = byte(glm::mix(pixels[1][k + 1] / 255.F, 0.74F, edge));
            }
    }
    constexpr float span = 2.F * ground_texture_metres / size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            auto const normal = glm::normalize(
                glm::vec3{heights[index(x - 1, y)] - heights[index(x + 1, y)],
                          heights[index(x, y - 1)] - heights[index(x, y + 1)], span});
            for (int j = 0; j < 3; ++j)
                pixels[2][index(x, y) * 4 + j] = byte(normal[j] * 0.5F + 0.5F);
            pixels[2][index(x, y) * 4 + 3] = 255;
        }
    for (std::size_t i = 0; i < pixels.size(); ++i)
        ground_textures_[i] = std::make_unique<GpuTexture>(
            device, vk::Extent2D{.width = size, .height = size}, pixels[i],
            i == 0 ? TextureColorSpace::Srgb : TextureColorSpace::Linear);
    ground_material_.parameters = {.metallic_factor = 0.0F, .roughness_factor = 1.0F};
    ground_material_.triplanar_scale = 1.F / ground_texture_metres;
    ground_material_.base_color.texture = ground_textures_[0].get();
    ground_material_.metallic_roughness.texture = ground_textures_[1].get();
    ground_material_.normal.texture = ground_textures_[2].get();

    // 16 x 16 tiles per chunk avoids thousands of tiny draws. Ground and
    // buildings use separate meshes so surface detail stays off the buildings.
    float const chunk_size = continent.chunk_size();
    auto const bounds = continent.bounds();

    struct PendingDraw {
        scene::ModelDefinition::Source model;
        glm::vec3 origin;
        int grass_level;
        MaterialInfo const *material;
        std::array<glm::vec3, 2> bounds;
    };

    std::vector<PendingDraw> pending;
    auto append_geometry = [&](Geometry &geometry, MaterialInfo const &material,
                               int grass_level = 0) {
        if (geometry.vertices.empty())
            return;
        auto lower = geometry.vertices.front().position;
        auto upper = lower;
        for (auto const &vertex : geometry.vertices) {
            lower = glm::min(lower, vertex.position);
            upper = glm::max(upper, vertex.position);
        }
        scene::ModelDefinition::Source model{std::move(geometry.vertices),
                                             std::move(geometry.indices)};
        // World-space triplanar materials do not consume UV tangents.
        if (&material != &ground_material_ && material.normal.texture)
            model.generate_tangents();
        pending.push_back({.model = std::move(model),
                           .origin = geometry.origin,
                           .grass_level = grass_level,
                           .material = &material,
                           .bounds = {lower, upper}});
    };
    // Small offline captures explicitly request every page at full resolution.
    // In game the first stream() call attaches the initial terrain to the scene.
    std::vector<ForestTree> offline_trees;
    std::vector<GroundPlant> offline_plants;
    if (!stream_) {
        std::array<Geometry, 8> grass{};
        for (float z = bounds.min.y; z < bounds.max.y; z += chunk_size) {
            for (float x = bounds.min.x; x < bounds.max.x; x += chunk_size) {
                GroundBounds const chunk{{x, z},
                                         glm::min(glm::vec2{x, z} + chunk_size, bounds.max)};
                ground_grass(grass, continent, chunk, false);
                if (!forest.understory.empty())
                    ground_understory(offline_plants, continent, chunk);
                for (auto page : ground_pages(continent, chunk)) {
                    Geometry terrain{
                        .origin = {page.min.x, 0, page.min.y}, .vertices = {}, .indices = {}};
                    ground(terrain, continent, page, GroundPaint{continent, page});
                    ground_batches_.push_back({page.min, page.max, pending.size()});
                    append_geometry(terrain, ground_material_);
                }
                for (auto &[id, geometry] :
                     scenery(continent, chunk, false, offline_trees, use_models)) {
                    if (geometry.vertices.empty())
                        continue;
                    if (id)
                        buildings_.emplace_back(pending.size(), id);
                    append_geometry(geometry, material_);
                }
            }
        }
        for (int group = 0; group < 8; ++group)
            append_geometry(grass[group], material_, group + 1);
    }
    if (auto const mill = continent.anchors().find("MillWheel");
        mill != continent.anchors().end() && !models.wheel) {
        auto const hub = mill->second;
        Geometry wheel{.origin = hub, .vertices = {}, .indices = {}};
        // A timber beam in the rotating YZ plane, extruded across the wheel.
        auto beam = [&](glm::vec3 a, glm::vec3 b, float width, float thickness, glm::vec3 color) {
            auto const u = b - a, v = glm::vec3{width, 0, 0},
                       w = glm::normalize(glm::cross(u, v)) * thickness;
            auto const corner = hub + a - (v + w) * .5F;
            wheel.quad(corner, v, u, color);
            wheel.quad(corner + w, u, v, color);
            wheel.quad(corner, u, w, color);
            wheel.quad(corner + v, w, u, color);
            wheel.quad(corner, w, v, color);
            wheel.quad(corner + u, v, w, color);
        };
        constexpr int buckets = 24;
        auto radial = [](int k) {
            float const angle = k * 2.F * std::numbers::pi_v<float> / buckets;
            return glm::vec3{0, std::cos(angle), std::sin(angle)};
        };
        auto const oak = glm::vec3{.265F, .118F, .044F};
        for (int k = 0; k < buckets; ++k) {
            auto const a = radial(k), b = radial(k + 1);
            for (float x : {-.42F, .42F}) {
                auto const center = glm::vec3{x, 0, 0};
                beam(center + a * 2.26F, center + b * 2.26F, .14F, .21F, oak);
                beam(center + a * 1.94F, center + b * 1.94F, .105F, .105F, oak * .6F);
                if (k % 2 == 0)
                    beam(center, center + a * 2.18F, .13F, .13F, oak * .85F);
            }
            beam(a * 2.08F, a * 2.57F, .98F, .09F, oak * (k % 2 == 0 ? 1.1F : .85F));
        }
        wheel.ellipsoid(hub, {.64F, .39F, .39F}, oak * .58F);
        for (auto const &part : continent.blocks())
            if (part.building && glm::all(glm::lessThanEqual(part.min, hub)) &&
                glm::all(glm::greaterThanEqual(part.max, hub))) {
                buildings_.emplace_back(pending.size(), part.building);
                break;
            }
        if (stream_)
            stream_->wheel = pending.size();
        append_geometry(wheel, material_);
    }
    if (stream_) {
        stream_->first_wing = pending.size();
        Geometry wing{.origin = {}, .vertices = {}, .indices = {}};
        glm::vec3 const feathers{0.052F, 0.065F, 0.085F};
        wing.triangle({0, 0, 0.38F}, {0, 0, -0.45F}, {0.42F, 0.07F, 0.04F}, feathers, true);
        wing.triangle({0.42F, 0.07F, 0.04F}, {0, 0, -0.45F}, {0.98F, -0.12F, -0.26F}, feathers,
                      true);
        append_geometry(wing, material_);
        // Local +Z is forward. Head and legs pivot at the neck and hips.
        for (auto species : {Stream::Sheep, Stream::Deer, Stream::Goat}) {
            bool const deer = species == Stream::Deer;
            bool const sheep = species == Stream::Sheep;
            glm::vec3 const coat = sheep  ? glm::vec3{0.91F, 0.83F, 0.68F}
                                   : deer ? glm::vec3{0.46F, 0.19F, 0.055F}
                                          : glm::vec3{0.33F, 0.27F, 0.23F};
            glm::vec3 const dark{0.064F, 0.042F, 0.031F};
            auto const face = sheep ? dark : coat;
            Geometry body{.origin = {}, .vertices = {}, .indices = {}};
            float const width = sheep ? 0.32F : 0.22F;
            body.ellipsoid({0, 0.08F, 0}, {width, sheep ? 0.34F : 0.265F, 0.63F}, coat);
            for (float z : {-0.35F, 0.34F})
                body.ellipsoid({0, 0.035F, z}, {width * 0.97F, 0.27F, 0.285F}, coat);
            body.ellipsoid({0, 0.09F, -0.61F}, {0.073F, 0.12F, 0.085F}, {0.9F, 0.79F, 0.6F});
            append_geometry(body, material_);
            Geometry head{.origin = {}, .vertices = {}, .indices = {}};
            float const neck = deer ? 0.48F : 0.22F;
            head.ellipsoid({0, neck * 0.43F, 0.04F}, {0.145F, neck * 0.59F + 0.085F, 0.16F}, coat);
            head.ellipsoid({0, neck, 0.17F}, {0.14F, 0.157F, 0.205F}, face);
            head.ellipsoid({0, neck - 0.058F, 0.32F}, {0.105F, 0.093F, 0.143F}, face * 0.82F);
            head.ellipsoid({0, neck - 0.053F, 0.44F}, {0.07F, 0.05F, 0.04F}, dark);
            for (float side : {-1.F, 1.F}) {
                float const x = side * 0.14F;
                head.box({x - 0.018F, neck + 0.012F, 0.2F}, {x + 0.018F, neck + 0.058F, 0.24F},
                         {0.01F, 0.01F, 0.01F});
                head.triangle({x, neck + 0.02F, 0.08F}, {2.1F * x, neck + 0.22F, 0.02F},
                              {x, neck + 0.13F, 0.18F}, coat, true);
                if (!sheep) {
                    glm::vec3 const horn{0.77F, 0.58F, 0.34F};
                    head.triangle({x, neck + 0.1F, 0.09F}, {1.75F * x, neck + 0.46F, -0.14F},
                                  {x * 0.44F, neck + 0.11F, 0.19F}, horn, true);
                    if (deer)
                        head.triangle({x * 1.24F, neck + 0.25F, 0.03F},
                                      {x * 2.4F, neck + 0.39F, 0.18F},
                                      {x * 1.08F, neck + 0.19F, 0.065F}, horn, true);
                }
            }
            append_geometry(head, material_);
            Geometry leg{.origin = {}, .vertices = {}, .indices = {}};
            auto const length = Stream::leg_length[species];
            leg.ellipsoid({0, -0.12F, 0}, {0.087F, 0.24F, 0.095F}, coat);
            leg.box({-0.037F, -length, -0.036F}, {0.037F, -0.1F, 0.036F}, face);
            leg.box({-0.061F, -length, -0.058F}, {0.061F, 0.078F - length, 0.085F}, dark);
            append_geometry(leg, material_);
        }
    }
    // Independent corners allow a dry cell to collapse without moving a wet neighbour.
    Geometry grid{.origin = {}, .vertices = {}, .indices = {}};
    for (int z = 0; z < WaterGrid::side; ++z)
        for (int x = 0; x < WaterGrid::side; ++x) {
            auto const base = static_cast<std::uint32_t>(grid.vertices.size());
            for (int k = 0; k < 4; ++k)
                grid.vertices.push_back({.position = {float(x), Terrain::spacing, float(z)},
                                         .uv = {float(k & 1), float(k >> 1)}});
            for (auto k : {0, 2, 3, 0, 3, 1})
                grid.indices.push_back(base + k);
        }
    water_material_ = material_;
    water_material_.parameters.roughness_factor = 0.22F;
    models_.reserve(pending.size());
    std::vector<GpuBuffer> staging;
    staging.reserve(pending.size() * 2);
    one_time_submit(device, [&](vk::raii::CommandBuffer const &commands) {
        UploadBatch batch{commands, staging};
        water_model_ = std::make_unique<scene::GpuModel>(
            GpuMesh{device, grid.vertices, std::span<std::uint32_t const>{grid.indices}, &batch});
        for (auto const &entry : pending)
            models_.push_back(std::make_unique<scene::GpuModel>(
                GpuMesh{device, entry.model.vertices(0), entry.model.indices(0), &batch}));
    });
    draws_.reserve(pending.size());
    for (std::size_t index = 0; index < pending.size(); ++index) {
        auto const &entry = pending[index];
        if (entry.grass_level != 0)
            grass_batches_.push_back({.draw_index = draws_.size(), .level = entry.grass_level});
        draws_.push_back({.asset = models_[index].get(), .material = entry.material});
        auto &state = draws_.back().state;
        state.world_transform = glm::translate(glm::mat4{1.0F}, entry.origin);
        state.visible = entry.grass_level <= 4;
        state.local_bounds = entry.bounds;
    }
    for (auto const &plant : offline_plants)
        draws_.push_back(plant.instantiate(forest.understory.at(plant.species)));
    if (!stream_ && !forest.lods.empty())
        for (auto const &tree : offline_trees)
            draws_.push_back(tree.instantiate(forest.lods.front().models.at(tree.species)));
    if (stream_) {
        auto const first = stream_->first_wing;
        for (auto &part : std::span{draws_}.subspan(first))
            part.state.visible = false;
        // The batch contains one wing followed by one body, head and leg per species.
        auto const wing = draws_[first];
        std::vector<scene::Model> const parts(draws_.begin() + first + 1, draws_.end());
        draws_.erase(draws_.begin() + first, draws_.end());
        draws_.insert(draws_.end(), 2 * Stream::flock_count * Stream::birds_per_flock, wing);
        for (std::size_t species = 0; species < stream_->herds.size(); ++species) {
            stream_->herds[species] = draws_.size();
            for (int animal = 0; animal < 4 * Stream::herd_size; ++animal) {
                draws_.push_back(parts[species * 3]);
                draws_.push_back(parts[species * 3 + 1]);
                draws_.insert(draws_.end(), 4, parts[species * 3 + 2]);
            }
        }
        stream_->herd_part_count = draws_.size() - stream_->herds.front();
    }
    // Wildlife expands its temporary mesh list above. Register fixed buildings only
    // after those draw indices are final so streaming retains each textured model.
    for (auto &[id, model] : models.buildings) {
        buildings_.emplace_back(draws_.size(), id);
        draws_.push_back(std::move(model));
    }
    if (models.wheel) {
        if (stream_)
            stream_->wheel = draws_.size();
        auto const hub = glm::vec3(models.wheel->state.world_transform[3]);
        for (auto const &part : continent.blocks())
            if (part.building && glm::all(glm::lessThanEqual(part.min, hub)) &&
                glm::all(glm::greaterThanEqual(part.max, hub))) {
                buildings_.emplace_back(draws_.size(), part.building);
                break;
            }
        draws_.push_back(std::move(*models.wheel));
    }
    if (stream_)
        stream_->first_fortification = draws_.size();
    for (auto &model : models.fortifications)
        draws_.push_back(std::move(model));
}

} // namespace lc1

namespace lc1 {

void ContinentView::animate_wildlife(std::span<scene::Model *> placements, glm::vec3 observer,
                                     float delta_seconds, double hour)
{
    auto &state = *stream_;
    if (state.wheel && water_) {
        auto &wheel = placements[*state.wheel]->state;
        auto const hub = glm::vec3(wheel.world_transform[3]);
        float const immersion = water_->depth_at(*continent_, hub - glm::vec3{0, 2.57F, 0});
        if (wheel.visible && immersion > 0) {
            state.wheel_angle -= delta_seconds * std::min(.52F, immersion);
            wheel.world_transform = glm::rotate(glm::translate(glm::mat4(1), hub),
                                                state.wheel_angle, glm::vec3{1, 0, 0});
        }
    }
    state.flight_time += delta_seconds;
    // Each flight follows a fixed orbit. Exchange distant orbits at zero scale.
    constexpr float span = 176.F;
    auto const eye = glm::vec2{observer.x, observer.z};
    auto const cell = glm::floor(eye / span);
    auto index = state.first_wing;
    for (int i = 0; i < Stream::flock_count; ++i) {
        glm::vec2 const site = cell + glm::vec2{i % 2, i / 2};
        auto const center = site * span;
        float const phase = ground_noise(site, 4096) * 6.28F;
        float const t = state.flight_time * 0.24F + phase;
        glm::vec2 const radial{std::cos(t), std::sin(t)};
        glm::vec2 const tangent{-radial.y, radial.x};
        float const fade = 1.F - glm::smoothstep(110.F, span, glm::distance(center, eye));
        for (int j = 0; j < Stream::birds_per_flock; ++j) {
            float const rank = (j + 1) / 2;
            auto const p = center + radial * (32.F + (j % 2 ? 1.F : -1.F) * rank * 3.F) -
                           tangent * rank * 3.5F;
            float const altitude =
                std::max(26.F, Terrain::relief(*continent_, p) + 14.F) + 2.F * std::sin(t * 2 + j);
            auto const body =
                glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{p.x, altitude, p.y}), -t,
                            glm::vec3{0, 1, 0});
            float const flap = 0.12F + 0.53F * std::sin(state.flight_time * 12.F + j * 2.F) *
                                           glm::smoothstep(-0.5F, 0.6F, std::sin(3 * t + j));
            for (float side : {-1.F, 1.F}) {
                auto &wing = placements[index++]->state;
                wing.visible = fade > 0;
                if (!wing.visible)
                    continue;
                auto const oriented = glm::rotate(body, side * flap + 0.19F, glm::vec3{0, 0, 1});
                wing.world_transform = glm::scale(oriented, glm::vec3{side, 1, 1} * fade);
            }
        }
    }
    for (auto *part : placements.subspan(state.herds.front(), state.herd_part_count))
        part->state.visible = false;
    // Four neighbouring grazing grounds, with a continuous fade at the cell boundary.
    // Their positions and phases depend on geography, never on the frame rate.
    constexpr float range = 84.F;
    glm::vec2 const origin{-17, 47};
    auto const nearest = glm::floor((eye - origin) / range);
    float const daylight =
        glm::smoothstep(5.F, 7.F, float(hour)) * (1.F - glm::smoothstep(18.F, 20.F, float(hour)));
    for (int i = 0; i < 4; ++i) {
        auto const site = nearest + glm::vec2{i % 2, i / 2};
        auto const center = site * range + origin;
        auto const *region = continent_->region_at(center);
        if (!region || !region->walkable() || continent_->geography(center).y > 0)
            continue;
        auto const type = region->type;
        auto const species =
            type == RegionType::Plain ? Stream::Sheep
            : type == RegionType::Forest || type == RegionType::Taiga || type == RegionType::Tundra
                ? Stream::Deer
                : Stream::Goat;
        float const fade = 1.F - glm::smoothstep(56.F, range, glm::distance(center, eye));
        if (fade <= 0)
            continue;
        for (int j = 0; j < Stream::herd_size; ++j) {
            float const seed = ground_noise(site + glm::vec2{float(j * 17), 41}, 4096);
            float const phase = seed * 6.28F;
            float const t = state.flight_time * (0.14F + seed * 0.05F) + phase;
            // Slow along the arc to graze, then bed down around the same pasture at night.
            float const angle = t - 0.94F * std::sin(t);
            glm::vec2 const radial{std::cos(angle), std::sin(angle)};
            glm::vec2 const tangent{-radial.y, radial.x};
            auto const anchor = center + glm::vec2{(j % 2) * 6 - 3, (j / 2) * 6 - 3};
            auto const wander = anchor + radial * ((2.8F + seed * 2.F) * daylight);
            auto const away = wander - eye;
            float const distance = glm::length(away);
            float const alert = 1.F - glm::smoothstep(1.5F, 9.F, distance);
            auto const escape = away / std::max(distance, 0.001F);
            auto const p = wander + escape * (5.F * alert);
            auto const ground = continent_->exterior(p);
            auto const *pasture = continent_->region_at(p);
            if (!ground || ground->height < -0.05F || ground->normal.y < 0.75F || !pasture ||
                !pasture->walkable() || continent_->location_at(p) || continent_->road_at(p))
                continue;
            float const pace = std::max(alert, 0.5F - 0.5F * std::cos(angle));
            float const stride = std::sin(state.flight_time * 8.F + phase) * pace * 0.5F;
            float const scale =
                fade * (j == 3 ? 0.71F : 1.F) * (species == Stream::Deer ? 1.14F : 0.92F);
            auto const heading =
                glm::mix(glm::mix(glm::vec2{std::cos(phase), std::sin(phase)}, tangent, daylight),
                         escape, alert);
            float const sleep = (1.F - daylight) * (1.F - alert);
            float const hip = Stream::leg_length[species] * (1.F - 0.64F * sleep);
            auto pose =
                glm::translate(glm::mat4{1}, glm::vec3{p.x, ground->height + scale * hip, p.y});
            pose =
                glm::scale(glm::rotate(pose, std::atan2(heading.x, heading.y), glm::vec3{0, 1, 0}),
                           glm::vec3{scale});
            auto part = state.herds[species] + (i * Stream::herd_size + j) * 6;
            auto draw = [&](glm::mat4 const &transform) {
                auto &model = placements[part++]->state;
                model.visible = true;
                model.world_transform = transform;
            };
            draw(pose);
            float const grazing =
                daylight * (1.F - alert) * (1.F - pace) * (1.08F + 0.2F * std::sin(4 * t));
            draw(glm::rotate(glm::translate(pose, glm::vec3{0, 0.13F, 0.44F}),
                             grazing + 0.32F * sleep, glm::vec3{1, 0, 0}));
            for (float x : {-1.F, 1.F})
                for (float z : {-1.F, 1.F})
                    draw(glm::rotate(glm::translate(pose, glm::vec3{0.15F * x, 0, 0.35F * z}),
                                     glm::mix(stride * x * z, 1.2F * z, sleep),
                                     glm::vec3{1, 0, 0}));
        }
    }
}

void ContinentView::set_grass_density(int density)
{
    stream_->density = density;
    for (auto &[node, chunk] : stream_->resident)
        for (auto &page : chunk.pages)
            for (int i = 0; i < int(page.grass.size()); ++i)
                if (auto *placement = page.grass[i].placement)
                    placement->state.visible = i < density;
}

std::size_t ContinentView::grass_capacity_slack() const
{
    // Reserve room for nearby grass so streaming does not resize the frame slots on every page.
    std::size_t used = 0;
    for (auto const &[node, chunk] : stream_->resident)
        for (auto const &page : chunk.pages)
            if (page.detail)
                used += std::ranges::count_if(page.grass,
                                              [](auto const &g) { return g.placement != nullptr; });
    constexpr std::size_t budget = 8 * 100;
    return used < budget ? budget - used : 0;
}

bool ContinentView::stream(scene::Scene &scene, Terrain const &terrain,
                           std::span<scene::Model *> placements, glm::vec3 observer,
                           std::optional<glm::vec3> camera)
{
    auto &state = *stream_;
    glm::vec2 const eye{observer.x, observer.z};
    bool const first = !displayed_;
    if (first || terrain != displayed_)
        sync_terrain(scene, terrain, placements);
    if (state.submitted) {
        if (state.submitted->transfer.fence.getStatus() == vk::Result::eNotReady)
            return false;
        state.submitted.reset();
    }
    state.update_horizon(scene, observer, camera.value_or(observer));
    if (state.settled && glm::distance(*state.settled, eye) < 8.F)
        return true;
    state.settled.reset();
    for (auto *model : placements.subspan(state.first_fortification)) {
        auto const &center = model->state.world_transform[3];
        model->state.visible = glm::distance(eye, glm::vec2{center.x, center.z}) <= landmark_range;
    }
    for (auto [index, id] : buildings_) {
        auto const &f = continent_->foundations()[id - 1];
        auto const range = landmark(f) ? landmark_range : settlement_range;
        placements[index]->state.visible =
            !terrain.collapsed(id) &&
            glm::distance(eye, glm::clamp(eye, f.bounds.min, f.bounds.max)) <= range;
    }
    constexpr float load_radius = 112, release_radius = 160;
    auto distance = [&](GroundBounds bounds) {
        return glm::distance(eye, glm::clamp(eye, bounds.min, bounds.max));
    };
    auto const size = continent_->chunk_size();
    auto const extent = continent_->chunk_count();
    auto const relative = (eye - continent_->bounds().min) / size;
    auto focus = glm::ivec2(glm::clamp(relative, glm::vec2{0}, glm::vec2(extent - 1)));
    // Don't rebuild the rings while pacing back and forth on a chunk boundary.
    if (state.focus && glm::all(glm::lessThan(glm::abs(relative - (glm::vec2(*state.focus) + .5F)),
                                              glm::vec2{.625F})))
        focus = *state.focus;

    std::unique_ptr<PageUpload> ready;
    if (state.job.valid()) {
        if (state.job.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
            return false;
        ready = state.job.get();
        if (state.source != terrain || (ready->focus && *ready->focus != focus))
            ready.reset();
    }
    if (!ready) {
        struct Request {
            float distance;
            TerrainNode node;
            std::size_t index;
            GroundBounds bounds;
            bool detail;
        };

        std::vector<Request> requests;
        std::vector<TerrainNode> add, remove;
        if (state.focus != focus || !state.dirty_nodes.empty()) {
            auto nodes = terrain_lod(extent, focus);
            std::ranges::sort(nodes);
            for (auto node : nodes)
                if (!state.resident.contains(node))
                    add.push_back(node);
                else if (state.dirty_nodes.contains(node)) {
                    add.push_back(node);
                    remove.push_back(node);
                }
            for (auto const &[node, chunk] : state.resident)
                if (!std::ranges::binary_search(nodes, node))
                    remove.push_back(node);
        }
        else {
            for (auto const &[node, chunk] : state.resident) {
                if (node.span)
                    continue;
                for (std::size_t i = 0; i < chunk.pages.size(); ++i) {
                    auto const &page = chunk.pages[i];
                    auto const d = distance(page.bounds);
                    if (page.detail ? d > release_radius : d <= load_radius)
                        requests.push_back({d, node, i, page.bounds, !page.detail});
                }
            }
            if (requests.empty()) {
                state.settled = eye;
                return true;
            }
            std::ranges::sort(requests, {}, &Request::distance);
            if (requests.size() > 4)
                requests.resize(4);
        }
        auto prepare = [batches = state.forest.batches,
                        has_understory = !state.forest.understory.empty(), device = device_,
                        continent = continent_, terrain, edits = state.edits, eye,
                        use_models = state.use_models, has_forest = !state.forest.lods.empty(),
                        focus, size, add = std::move(add), remove = std::move(remove),
                        requests = std::move(requests)]() mutable {
            auto upload = std::make_unique<PageUpload>(*device);
            auto batch = upload->transfer.begin();
            auto const &commands = batch.commands;
            auto mesh = [&](Geometry const &g) {
                return std::make_unique<scene::GpuModel>(GpuMesh{
                    *device, g.vertices, std::span<std::uint32_t const>{g.indices}, &batch});
            };
            auto make_page = [&](GroundBounds bounds, bool detail) {
                Geometry surface{
                    .origin = {bounds.min.x, 0, bounds.min.y}, .vertices = {}, .indices = {}};
                if (detail)
                    surface = detailed_ground(*continent, terrain, bounds, *edits);
                else
                    ground(surface, *continent, bounds, GroundPaint{*continent, bounds}, {}, true);
                StreamPage page{bounds, detail, {mesh(surface)}};
                if (detail) {
                    std::array<Geometry, 8> grass{};
                    for (auto &group : grass)
                        group.origin = surface.origin;
                    ground_grass(grass, *continent, bounds, true);
                    if (has_understory)
                        ground_understory(page.understory, *continent, bounds);
                    for (std::size_t i = 0; i < grass.size(); ++i)
                        if (!grass[i].vertices.empty())
                            page.grass[i].asset = mesh(grass[i]);
                }
                return page;
            };
            if (requests.empty()) {
                upload->focus = focus;
                upload->remove = std::move(remove);
            }
            auto const map = continent->bounds();
            for (auto node : add) {
                auto &chunk = upload->chunks[node];
                auto const lo = map.min + glm::vec2{node.x, node.z} * size;
                GroundBounds const bounds{lo,
                                          glm::min(lo + size * std::max(1, node.span), map.max)};
                if (!node.span) {
                    for (auto page : ground_pages(*continent, bounds)) {
                        auto const d = glm::distance(eye, glm::clamp(eye, page.min, page.max));
                        chunk.pages.push_back(make_page(page, d <= 32.F));
                    }
                }
                else {
                    auto grid = terrain_grid(node, bounds, size);
                    Geometry surface{.origin = {lo.x, 0, lo.y},
                                     .vertices = {},
                                     .indices = std::move(grid.indices)};
                    surface.vertices.reserve(grid.points.size());
                    GroundPaint const paint{*continent, bounds};
                    for (auto point : grid.points) {
                        auto const sample = continent->exterior(point).value();
                        auto const region =
                            continent->region_at(glm::min(point, map.max - .01F))->type;
                        surface.terrain_vertex({point.x, sample.height, point.y}, sample.normal,
                                               paint(point, sample.height, sample.normal, region));
                    }
                    chunk.pages.push_back({bounds, false, {mesh(surface)}});
                }
                std::vector<ForestTree> trees;
                if (node.span <= 1) {
                    for (auto &[id, g] :
                         scenery(*continent, bounds, node.span != 0, trees, use_models))
                        if (!g.vertices.empty())
                            chunk.scenery[id].asset = mesh(g);
                }
                else {
                    if (node.span * size <= landmark_range) {
                        auto [houses, landmarks] =
                            settlement_meshes(*continent, terrain, bounds,
                                              node.span * size <= settlement_range, use_models);
                        if (!houses.vertices.empty())
                            chunk.houses.asset = mesh(houses);
                        if (!landmarks.vertices.empty())
                            chunk.landmarks.asset = mesh(landmarks);
                    }
                    if (!batches.empty() && node.span * size <= forest_range) {
                        Geometry unused{.origin = {lo.x, 0, lo.y}, .vertices = {}, .indices = {}};
                        wild_landscape(unused, *continent, bounds, true, trees, node.span);
                    }
                }
                std::erase_if(trees,
                              [&](auto const &tree) { return terrain.managed_tree(tree.root); });
                if (has_forest && !trees.empty()) {
                    float const side = node.span <= 1 ? 64.F : 512.F;
                    int const width = int(std::ceil((bounds.max.x - lo.x) / side));
                    std::map<int, std::vector<ForestTree>> groups;
                    for (auto &tree : trees) {
                        auto cell = glm::ivec2((glm::vec2{tree.root.x, tree.root.z} - lo) / side);
                        groups[cell.y * width + cell.x].push_back(tree);
                    }
                    for (auto &[index, group] : groups) {
                        auto const center =
                            lo + (glm::vec2{index % width, index / width} + .5F) * side;
                        auto &grove = chunk.groves.emplace_back(Grove{center, {}});
                        if (!batches.empty()) {
                            Geometry g{.origin = {lo.x, 0, lo.y}, .vertices = {}, .indices = {}};
                            auto const &first = *batches.at(group.front().species);
                            g.vertices.reserve(group.size() * first.vertices(0).size());
                            g.indices.reserve(group.size() * first.indices(0).size());
                            // A coarse sample represents a wider stand of the same species.
                            for (auto const &tree : group)
                                append_tree(g, tree, *batches.at(tree.species),
                                            std::max(1, node.span));
                            grove.crowns.asset = mesh(g);
                        }
                        if (node.span <= 1)
                            grove.trees = std::move(group);
                    }
                }
            }
            for (auto const &r : requests)
                upload->changes.push_back({r.node, r.index, make_page(r.bounds, r.detail)});
            commands.end();
            return upload;
        };
        if (!first) {
            state.source = terrain;
            state.job = std::async(std::launch::async, std::move(prepare));
            return false;
        }
        ready = prepare();
    }

    // Submit the complete cover change at once. Keep the old models with the upload
    // until its fence covers all earlier frames on the same graphics queue.
    ready->transfer.submit(*device_);
    state.submitted = std::move(ready);
    auto &upload = *state.submitted;
    auto attach = [&](StreamMesh &mesh, glm::vec2 origin, MaterialInfo const &material,
                      bool visible) {
        scene::Model draw{.asset = mesh.asset.get(), .material = &material};
        draw.state.world_transform = glm::translate(glm::mat4{1}, glm::vec3{origin.x, 0, origin.y});
        draw.state.local_bounds = mesh.asset->meshes().front().bounds();
        draw.state.visible = visible;
        mesh.placement = scene.add_model(std::move(draw));
    };
    auto attach_page = [&](StreamPage &page) {
        attach(page.ground, page.bounds.min, ground_material_, true);
        for (int i = 0; i < int(page.grass.size()); ++i)
            if (page.grass[i].asset)
                attach(page.grass[i], page.bounds.min, material_, i < state.density);
    };
    auto detach_page = [&](StreamPage const &page) {
        scene.remove_model(page.ground.placement);
        for (auto const &plant : page.understory)
            if (plant.placement)
                scene.remove_model(plant.placement);
        for (auto const &g : page.grass)
            if (g.placement)
                scene.remove_model(g.placement);
    };
    if (upload.focus) {
        for (auto &[node, chunk] : upload.chunks) {
            for (auto &page : chunk.pages)
                attach_page(page);
            for (auto &[id, mesh] : chunk.scenery)
                attach(mesh, chunk.pages.front().bounds.min, material_,
                       !id || !terrain.collapsed(id));
            for (auto &grove : chunk.groves)
                if (grove.crowns.asset)
                    attach(grove.crowns, chunk.pages.front().bounds.min, material_, false);
            for (auto *layer : {&chunk.houses, &chunk.landmarks})
                if (layer->asset)
                    attach(*layer, chunk.pages.front().bounds.min, material_, true);
        }
        state.resident.merge(upload.chunks);
        for (auto node : upload.remove) {
            auto old = state.resident.extract(node);
            for (auto const &grove : old.mapped().groves) {
                if (grove.crowns.placement)
                    scene.remove_model(grove.crowns.placement);
                for (auto const &tree : grove.trees)
                    if (tree.placement)
                        scene.remove_model(tree.placement);
            }
            for (auto const *layer : {&old.mapped().houses, &old.mapped().landmarks})
                if (layer->placement)
                    scene.remove_model(layer->placement);
            for (auto const &page : old.mapped().pages)
                detach_page(page);
            for (auto const &[id, mesh] : old.mapped().scenery)
                scene.remove_model(mesh.placement);
            // A collapse can replace the same node key. Keep the previous GPU
            // buffers in the submitted batch until its fence signals.
            if (auto fresh = upload.chunks.extract(node); fresh)
                state.resident.insert(std::move(fresh));
            upload.chunks.insert(std::move(old));
        }
        state.dirty_nodes.clear();
        state.focus = upload.focus;
        state.forest_eye.reset();
        state.update_horizon(scene, observer, camera.value_or(observer));
    }
    for (auto &[node, index, page] : upload.changes) {
        auto const d = distance(page.bounds);
        if (page.detail ? d > release_radius : d < load_radius)
            continue;
        auto &previous = state.resident.at(node).pages[index];
        attach_page(page);
        page.update_understory(scene, state.forest, eye);
        detach_page(previous);
        std::swap(page, previous);
    }
    spdlog::debug("[terrain] streamed pages={} resident nodes={} initial={}", upload.changes.size(),
                  state.resident.size(), first);
    return false;
}

void ContinentView::sync_buildings(scene::Scene &scene, Terrain const &terrain,
                                   std::span<scene::Model *> placements)
{
    for (auto [index, id] : buildings_)
        placements[index]->state.visible = draws_[index].state.visible = !terrain.collapsed(id);
    if (stream_)
        for (auto &[node, chunk] : stream_->resident)
            for (auto &[id, mesh] : chunk.scenery)
                if (id)
                    mesh.placement->state.visible = !terrain.collapsed(id);
    Geometry debris{.origin = {}, .vertices = {}, .indices = {}};
    for (auto id : terrain.ruins()) {
        auto const &f = continent_->foundations()[id - 1];
        for (float x = f.bounds.min.x + 0.5F; x < f.bounds.max.x; x += 1.25F)
            for (float z = f.bounds.min.y + 0.5F; z < f.bounds.max.y; z += 1.25F) {
                float const noise = ground_noise({x, z}, 4096);
                glm::ivec3 p = glm::ivec3(glm::round(glm::vec3{x, f.bottom, z} / Terrain::spacing));
                while (terrain.sample(*continent_, p).density >= 0)
                    --p.y;
                while (terrain.sample(*continent_, p + glm::ivec3(0, 1, 0)).density < 0)
                    ++p.y;
                auto const base = glm::vec3(p) * Terrain::spacing;
                debris.box(base - glm::vec3{0.24F, 0, 0.2F},
                           base + glm::vec3{noise * 0.65F, 0.35F + noise * 0.24F, 0.25F},
                           glm::vec3{0.42F, 0.37F, 0.31F} * (0.6F + noise));
            }
    }
    if (debris.vertices.empty()) {
        if (rubble_draw_)
            rubble_draw_->state.visible = false;
        return;
    }
    auto asset = std::make_unique<scene::GpuModel>(
        GpuMesh{*device_, debris.vertices, std::span<std::uint32_t const>{debris.indices}});
    if (rubble_draw_)
        scene.remove_model(rubble_draw_);
    rubble_ = std::move(asset);
    rubble_draw_ = scene.add_model({.asset = rubble_.get(), .material = &material_});
}

void ContinentView::sync_water(scene::Scene &scene,
                               std::shared_ptr<WaterSurface const> const &water,
                               float delta_seconds)
{
    auto const settings = water ? water->settings : HydrologySettings{};
    delta_seconds *= float(settings.time_scale);
    water_time_ += delta_seconds;
    water_blend_ = std::min(1.F, water_blend_ + delta_seconds * settings.tick_rate);
    // Regional samples are vertices, including the dry endpoints on the bank.
    // Cache only the corners of quads that can contain water.
    if (water && !water_ && !water->regional.empty()) {
        constexpr int side = WaterGrid::side;
        float const span = continent_->chunk_size();
        float const spacing = span / side;
        float const scale = spacing / Terrain::spacing;
        auto const count = continent_->chunk_count();
        for (int z = 0; z < count.y; ++z)
            for (int x = 0; x < count.x; ++x) {
                auto const origin = continent_->bounds().min + glm::vec2{x, z} * span;
                if (!continent_->chunk_at(origin).inland_water)
                    continue;
                RegionalPage page{};
                page.chunk = {x, z};
                std::array<bool, WaterGrid::stride> active{};
                for (int j = 0; j <= side; ++j)
                    for (int i = 0; i <= side; ++i) {
                        auto const p = origin + glm::vec2{i, j} * spacing;
                        if (continent_->geography(p).y <= 0)
                            continue;
                        for (int v = std::max(0, j - 1); v <= std::min(side, j + 1); ++v)
                            for (int u = std::max(0, i - 1); u <= std::min(side, i + 1); ++u)
                                active[(v + 1) * WaterGrid::pitch + u + 1] = true;
                    }
                for (int slot = 0; slot < WaterGrid::stride; ++slot) {
                    if (!active[slot])
                        continue;
                    auto const p = origin + glm::vec2{slot % WaterGrid::pitch - 1,
                                                      slot / WaterGrid::pitch - 1} *
                                                spacing;
                    page.points.push_back(
                        {slot, continent_->geography(p).x, WaterStencil{*continent_, p}});
                }
                if (page.points.empty())
                    continue;
                page.model =
                    scene.add_model({.asset = water_model_.get(), .material = &water_material_});
                page.model->state.casts_shadow = false;
                page.model->state.world_transform =
                    glm::scale(glm::translate(glm::mat4{1}, glm::vec3{origin.x, 0, origin.y}),
                               glm::vec3{scale, 1, scale});
                regional_water_.push_back(std::move(page));
            }
        if (stream_) {
            // Pages sharing a halo must swap levels and start blending together.
            // Assign connected chunks to one batch, including diagonal corners.
            std::unordered_map<glm::ivec2, std::size_t> remaining;
            for (std::size_t i = 0; i < regional_water_.size(); ++i)
                remaining.emplace(regional_water_[i].chunk, i);
            auto &groups = stream_->water_group;
            groups.resize(regional_water_.size());
            stream_->nearby_water.clear();
            std::vector<glm::ivec2> stack;
            for (auto const &page : regional_water_) {
                if (!remaining.contains(page.chunk))
                    continue;
                stack.push_back(page.chunk);
                auto const group = stream_->nearby_water.size();
                stream_->nearby_water.push_back(false);
                while (!stack.empty()) {
                    auto const here = stack.back();
                    stack.pop_back();
                    for (int z = -1; z <= 1; ++z)
                        for (int x = -1; x <= 1; ++x) {
                            auto it = remaining.find(here + glm::ivec2{x, z});
                            if (it == remaining.end())
                                continue;
                            groups[it->second] = group;
                            stack.push_back(it->first);
                            remaining.erase(it);
                        }
                }
            }
        }
    }
    if (!water && water_) {
        for (auto const &page : regional_water_)
            scene.remove_model(page.model);
        regional_water_.clear();
    }
    // Refresh nearby pages on arrival. Distribute distant uploads across
    // four render frames, always consuming the latest available snapshot.
    constexpr std::size_t batches = 4;
    if (stream_) {
        stream_->water_batch = (stream_->water_batch + 1) % batches;
        if (stream_->focus && (!water_ || stream_->focus != stream_->water_focus)) {
            auto &nearby = stream_->nearby_water;
            std::fill(nearby.begin(), nearby.end(), false);
            for (std::size_t i = 0; i < regional_water_.size(); ++i)
                if (glm::all(glm::lessThanEqual(
                        glm::abs(regional_water_[i].chunk - *stream_->focus), glm::ivec2{3})))
                    nearby[stream_->water_group[i]] = true;
        }
    }
    for (std::size_t i = 0; i < regional_water_.size(); ++i) {
        auto &page = regional_water_[i];
        auto const &points = page.points;
        auto *model = page.model;
        auto &placement = model->water;
        placement.time = water_time_;
        placement.blend = std::min(1.F, placement.blend + delta_seconds * settings.tick_rate);
        if (!page.pending && water != water_)
            page.pending = std::ranges::any_of(points, [&](auto const &point) {
                for (int index : point.stencil.indices)
                    if (index >= 0 && water_->regional[index] != water->regional[index])
                        return true;
                return false;
            });
        if (!page.pending)
            continue;
        if (placement.grid && stream_ && stream_->focus) {
            auto const group = stream_->water_group[i];
            if (!stream_->nearby_water[group] && group % batches != stream_->water_batch)
                continue;
        }
        page.pending = false;
        auto next = std::make_shared<WaterGrid>();
        next->regional = true;
        next->samples.resize(WaterGrid::stride, glm::vec4{0});
        float low = std::numeric_limits<float>::max(), high = -low;
        bool wet = false;
        for (auto const &[slot, bed, stencil] : points) {
            auto const sample = stencil.sample(water->regional);
            wet |= sample.x >= .005F;
            float const level = bed + sample.x;
            float previous = level;
            if (placement.grid) {
                auto const &old = placement.grid->samples[slot];
                if (old.z > 0)
                    previous = std::lerp(old.x, old.y, placement.blend);
            }
            // Two biased 12-bit speeds fit exactly in the float significand.
            // The solver bounds each component to [-4, 4] m/s.
            float const x = std::round(sample.y * 500) + 2048;
            float const z = std::round(sample.z * 500) + 2048;
            next->samples[slot] = {previous, level, sample.x, x + z * 4096};
            low = std::min(low, std::min(level, previous));
            high = std::max(high, std::max(level, previous));
        }
        placement.grid = std::move(next);
        placement.blend = 0;
        model->state.visible = wet;
        if (model->state.visible) {
            constexpr float g = Terrain::spacing;
            constexpr float end = WaterGrid::side * g;
            model->state.local_bounds =
                std::array{glm::vec3{-g, low, -g}, glm::vec3{end, high, end}};
        }
    }
    if (water != water_ || (stream_ && stream_->water_focus != stream_->focus)) {
        constexpr int side = WaterGrid::side;
        constexpr int pitch = WaterGrid::pitch;
        constexpr int stride = WaterGrid::stride;
        constexpr float g = Terrain::spacing;

        struct Page {
            std::shared_ptr<WaterGrid> grid = std::make_shared<WaterGrid>();
            int layers = 0;
            float low = std::numeric_limits<float>::max();
            float high = std::numeric_limits<float>::lowest();
        };

        // Keep the simulation snapshot intact. Only upload columns in the nearby
        // landscape, even when the observer moved between two water updates.
        auto area = continent_->bounds();
        if (stream_ && stream_->focus) {
            stream_->water_focus = stream_->focus;
            auto const size = continent_->chunk_size();
            auto const center = area.min + (glm::vec2(*stream_->focus) + .5F) * size;
            area = {center - 3.5F * size, center + 3.5F * size};
        }
        std::vector<std::size_t> visible;
        std::vector<glm::vec4> damp;
        if (water) {
            auto const &columns = water->columns;
            auto it = std::ranges::lower_bound(columns, area.min.x / g, {}, &WaterColumn::x);
            for (; it != columns.end() && it->x * g < area.max.x; ++it)
                if (it->z * g >= area.min.y && it->z * g < area.max.y)
                    visible.push_back(static_cast<std::size_t>(it - columns.begin()));
            for (auto const &w : water->damp)
                if (w.x >= area.min.x && w.x < area.max.x && w.z >= area.min.y && w.z < area.max.y)
                    damp.push_back(w);
        }
        // The field crosses page boundaries and includes recently dry columns.
        // Linear probing retains distinct cave layers at the same XZ.
        std::shared_ptr<WaterField> field;
        if (!visible.empty() || !damp.empty()) {
            field = std::make_shared<WaterField>();
            field->cells.resize(std::bit_ceil(2 * (visible.size() + damp.size())));
            auto put = [&](int x, int z, float top, float wet, glm::vec4 motion) {
                auto const mask = field->cells.size() - 1;
                auto slot = ((unsigned(x) * 73856093U) ^ (unsigned(z) * 19349663U)) & mask;
                while (field->cells[slot].position.w > 0)
                    slot = (slot + 1) & mask;
                field->cells[slot] = {{float(x), float(z), top, wet}, motion};
            };
            for (auto i : visible) {
                auto const &c = water->columns[i];
                auto v = water->velocity.empty() ? glm::vec2{} : water->velocity[i];
                put(c.x, c.z, float(c.y * g + c.depth), 1, {v, float(c.depth), c.y * g});
            }
            for (auto const &w : damp)
                put(int(w.x / g), int(w.z / g), w.y, w.w, {});
        }
        scene.set_water_field(std::move(field));
        std::map<std::pair<int, int>, Page> pages;
        if (water) {
            // Scatter the one-cell halo too, including diagonals. A neighbour may
            // have more flooded caves than this page, so levels are matched by height.
            for (auto i : visible) {
                auto const &c = water->columns[i];
                if (c.depth < 0.005F)
                    continue;
                int const x0 = c.x - ((c.x % side + side) % side);
                int const z0 = c.z - ((c.z % side + side) % side);
                int const dx = c.x - x0, dz = c.z - z0;
                for (int z = z0 - (dz == 0 ? side : 0); z <= z0 + (dz == side - 1 ? side : 0);
                     z += side)
                    for (int x = x0 - (dx == 0 ? side : 0); x <= x0 + (dx == side - 1 ? side : 0);
                         x += side) {
                        auto &page = pages[{x, z}];
                        auto &samples = page.grid->samples;
                        int const cell = (c.z - z + 1) * pitch + c.x - x + 1;
                        int layer = 0;
                        while (cell + layer * stride < int(samples.size()) &&
                               samples[cell + layer * stride].z > 0)
                            ++layer;
                        if (cell + layer * stride >= int(samples.size()))
                            samples.resize((layer + 1) * stride, glm::vec4{0});
                        float const top = c.y * g + c.depth;
                        // Integral part identifies the bed for temporal interpolation.
                        // The half step tags outdoor columns across steep rapids.
                        float const bed = float(c.y) + (water->exposed[i] ? 0.5F : 0.F);
                        samples[cell + layer * stride] = {top, top, float(c.depth), bed};
                        if (x == x0 && z == z0)
                            page.layers = std::max(page.layers, layer + 1);
                        page.low = std::min(page.low, top);
                        page.high = std::max(page.high, top);
                    }
            }
        }
        decltype(water_grids_) next;
        std::size_t draw = 0;
        for (auto &[key, page] : pages) {
            if (!page.layers)
                continue;
            auto &grid = next[key];
            grid = page.grid;
            if (auto old = water_grids_.find(key); old != water_grids_.end()) {
                auto const &before = old->second->samples;
                auto &samples = page.grid->samples;
                for (std::size_t i = 0; i < samples.size(); ++i) {
                    auto &s = samples[i];
                    if (s.z == 0)
                        continue;
                    for (std::size_t j = i % stride; j < before.size(); j += stride) {
                        auto const &b = before[j];
                        if (b.z > 0 && b.w == s.w) {
                            s.x = std::lerp(b.x, b.y, water_blend_);
                            page.low = std::min(page.low, s.x);
                            page.high = std::max(page.high, s.x);
                            break;
                        }
                    }
                }
                if (samples == before)
                    grid = old->second;
            }
            for (int layer = 0; layer < page.layers; ++layer) {
                if (draw == water_draws_.size()) {
                    auto *model = scene.add_model(
                        {.asset = water_model_.get(), .material = &water_material_});
                    model->state.casts_shadow = false;
                    water_draws_.push_back(model);
                }
                auto *model = water_draws_[draw++];
                model->water.grid = grid;
                model->water.layer = layer;
                model->state.world_transform =
                    glm::translate(glm::mat4{1}, glm::vec3{key.first * g, 0, key.second * g});
                // water_vertex rounds shoreline corners by up to one cell from the
                // half-cell offset grid. Include the displaced origin of every water ray.
                constexpr float low = -1.5F * g;
                constexpr float high = (side + .5F) * g;
                model->state.local_bounds =
                    std::array{glm::vec3{low, page.low, low}, glm::vec3{high, page.high, high}};
            }
        }
        while (water_draws_.size() > draw) {
            scene.remove_model(water_draws_.back());
            water_draws_.pop_back();
        }
        water_grids_ = std::move(next);
        water_ = water;
        water_blend_ = 0;
    }
    for (auto *model : water_draws_) {
        model->water.blend = water_blend_;
        model->water.time = water_time_;
    }
}

void ContinentView::sync_terrain(scene::Scene &scene, Terrain const &terrain,
                                 std::span<scene::Model *> placements)
{
    if (terrain == displayed_)
        return;
    if (stream_ && displayed_ && terrain.tree_roots() != displayed_->tree_roots()) {
        Terrain::TreeRoots changed_roots;
        std::ranges::set_symmetric_difference(terrain.tree_roots(), displayed_->tree_roots(),
                                              std::inserter(changed_roots, changed_roots.end()));
        for (auto &[node, chunk] : stream_->resident) {
            auto const low =
                continent_->bounds().min + glm::vec2{node.x, node.z} * continent_->chunk_size();
            auto const high = low + float(std::max(node.span, 1)) * continent_->chunk_size();
            if (!std::ranges::any_of(changed_roots, [&](auto root) {
                    return root.first >= low.x && root.first < high.x && root.second >= low.y &&
                           root.second < high.y;
                }))
                continue;
            // Hide the original immediately. The replacement batch also omits it
            // so a later change of LOD cannot bring the standing tree back.
            for (auto &grove : chunk.groves)
                std::erase_if(grove.trees, [&](auto const &tree) {
                    if (!terrain.managed_tree(tree.root))
                        return false;
                    if (tree.placement)
                        scene.remove_model(tree.placement);
                    return true;
                });
            stream_->dirty_nodes.insert(node);
        }
    }
    if (stream_ && displayed_ && terrain.ruins() != displayed_->ruins()) {
        // A merged skyline cannot toggle an individual house. Only regenerate
        // the leaves touched by a changed foundation, including across seams.
        std::vector<std::uint32_t> changed_ids;
        std::ranges::set_symmetric_difference(terrain.ruins(), displayed_->ruins(),
                                              std::back_inserter(changed_ids));
        for (auto const &[node, chunk] : stream_->resident) {
            if (node.span < 2 || node.span * continent_->chunk_size() > landmark_range)
                continue;
            auto const &area = chunk.pages.front().bounds;
            if (std::ranges::any_of(changed_ids, [&](auto id) {
                    auto const &foundation = continent_->foundations()[id - 1];
                    if (!foundation.appearance.model.empty())
                        return false;
                    auto const &box = foundation.bounds;
                    return glm::all(glm::lessThan(box.min, area.max)) &&
                           glm::all(glm::greaterThan(box.max, area.min));
                }))
                stream_->dirty_nodes.insert(node);
        }
    }
    if (stream_)
        stream_->settled.reset();
    sync_buildings(scene, terrain, placements);
    auto changed = terrain.changed_bricks(displayed_.value_or(Terrain{}));
    auto edits = std::make_shared<std::vector<glm::ivec3> const>(terrain.changed_bricks({}));
    if (stream_)
        stream_->edits = edits;
    else if (!displayed_)
        changed = SurfaceArea{*continent_, continent_->bounds(), *edits}.active;

    struct Replacement {
        std::size_t draw;
        StreamMesh *mesh;
        Geometry geometry;
    };

    std::vector<Replacement> replacements;
    auto refresh = [&](GroundBounds bounds, std::size_t draw, StreamMesh *mesh) {
        if (std::ranges::any_of(changed, [&](auto c) { return contains_brick(bounds, c); }))
            replacements.push_back(
                {draw, mesh, detailed_ground(*continent_, terrain, bounds, *edits)});
    };
    if (stream_) {
        for (auto &[node, chunk] : stream_->resident)
            for (auto &page : chunk.pages)
                if (page.detail)
                    refresh(page.bounds, 0, &page.ground);
    }
    else
        for (auto const &batch : ground_batches_)
            refresh({batch.min, batch.max}, batch.draw, nullptr);
    if (!replacements.empty()) {
        std::vector<std::unique_ptr<scene::GpuModel>> uploads;
        std::vector<GpuBuffer> staging;
        // Submit the whole edit together. Keep old scene assets alive until the
        // upload fence on the graphics queue has covered the preceding draws.
        one_time_submit(*device_, [&](vk::raii::CommandBuffer const &commands) {
            UploadBatch upload{commands, staging};
            for (auto const &[index, mesh, g] : replacements)
                uploads.push_back(std::make_unique<scene::GpuModel>(GpuMesh{
                    *device_, g.vertices, std::span<std::uint32_t const>{g.indices}, &upload}));
        });
        for (std::size_t i = 0; i < uploads.size(); ++i) {
            auto const index = replacements[i].draw;
            auto &gpu = uploads[i];
            scene::Model draw{.asset = gpu.get(), .material = &ground_material_};
            draw.state.world_transform =
                glm::translate(glm::mat4(1), replacements[i].geometry.origin);
            draw.state.local_bounds = gpu->meshes().front().bounds();
            auto *placement = scene.add_model(draw);
            if (auto *mesh = replacements[i].mesh) {
                scene.remove_model(mesh->placement);
                *mesh = {std::move(gpu), placement};
                continue;
            }
            scene.remove_model(placements[index]);
            placements[index] = placement;
            draws_[index] = std::move(draw);
            models_[index] = std::move(gpu);
        }
    }
    displayed_ = terrain;
}

std::span<ContinentView::GrassBatch const> ContinentView::grass_batches() const
{
    return grass_batches_;
}

std::span<scene::Model const> ContinentView::draw_items() const
{
    return draws_;
}

} // namespace lc1
