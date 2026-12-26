#pragma once
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/terrain/ground-noise.hpp"
#include "lc1/game/world/tree.hpp"

#include <cmath>
#include <limits>
#include <numbers>

namespace lc1 {
// A stateless spatial index: the same chunk-local grid drives collision and rendering.
// A stride above one is only used when sampling a distant forest for a merged draw.
struct LandscapeSite {
    enum class Kind { Tree, Rock, Sandstone };
    Kind kind;
    glm::vec3 base;
    glm::vec3 normal;
    float a, b, seed, cover, scale;
    bool alpine, highland, wooded;

    static constexpr float oak_scale = .85F, variation = .37F;
    static constexpr float max_radius = TreeDefinition::default_radius * (oak_scale + variation);

    // Road clearance sweeps a square along the centreline, including bends.
    static constexpr float road_clearance(float width)
    {
        return (width * .5F + max_radius) * std::numbers::sqrt2_v<float>;
    }

    float radius() const { return TreeDefinition::default_radius * scale; }

    glm::vec3 root() const { return base - glm::vec3{0, .1F * scale, 0}; }
};

template <class Visitor>
bool visit_landscape(Continent const &continent, GroundBounds chunk, GroundBounds query, int stride,
                     bool trunks_only, Visitor visit)
{
    bool const watershed = continent.touches_river({chunk.min - 18.F, chunk.max + 18.F});
    float const spacing = (watershed ? 3.2F : 8.F) * stride;
    auto const from =
        glm::ivec2(glm::floor((glm::max(query.min, chunk.min) - chunk.min) / spacing));
    auto const to = glm::ivec2(glm::floor((glm::min(query.max, chunk.max) - chunk.min) / spacing));
    for (int z = from.y; z <= to.y; ++z)
        for (int x = from.x; x <= to.x; ++x) {
            auto const origin = chunk.min + glm::vec2{x, z} * spacing;
            glm::vec2 const cell = origin / spacing;
            float const a = ground_noise(cell, 4096);
            float const b = ground_noise(cell + glm::vec2{17, 113}, 4096);
            glm::vec2 const p = origin + (0.08F + glm::vec2{a, b} * 0.84F) * spacing;
            if (glm::any(glm::lessThan(p, query.min)) || glm::any(glm::greaterThan(p, query.max)))
                continue;
            auto const *region = continent.region_at(p);
            if (!region || glm::any(glm::greaterThanEqual(p, chunk.max)))
                continue;
            auto const type = region->type;
            bool alpine = false;
            float bank_distance = std::numeric_limits<float>::max();
            if (watershed && type == RegionType::Plain) {
                for (auto const &r : continent.rivers()) {
                    auto const axis = r.to - r.from;
                    auto const t =
                        std::clamp(glm::dot(p - r.from, axis) / glm::dot(axis, axis), 0.F, 1.F);
                    auto const distance = glm::distance(p, r.from + t * axis);
                    alpine |= r.elevations.x > 0 && distance < 18.F;
                    bank_distance = std::min(bank_distance, distance - r.radius);
                }
            }
            bool const wooded = type == RegionType::Taiga || type == RegionType::Forest || alpine;
            bool const dry = type == RegionType::Wasteland;
            bool const island = type == RegionType::Archipelago;
            bool const highland = type == RegionType::Highlands;
            if ((trunks_only || stride > 1) && (highland || dry))
                continue;
            if ((!wooded && !dry && !island && !highland) || continent.geography(p).y > 0)
                continue;
            float const seed = ground_noise(cell + glm::vec2{251, 41}, 4096);
            float const cover = ground_noise(p / (alpine ? 9.F : 57.F), 4096);
            float const density = highland ? .36F : dry ? 0.1F : island ? 0.32F : 1.35F;
            if ((!alpine && seed > density * cover) || continent.location_at(p) ||
                std::ranges::any_of(continent.chunk_at(p).roads, [&](auto index) {
                    auto const &road = continent.roads()[index];
                    return road.contains(p, LandscapeSite::road_clearance(road.width) -
                                                road.width * .5F);
                }))
                continue;
            auto const sample = continent.exterior(p);
            if (!sample || sample->height < 0 || (!highland && sample->height > 105.F) ||
                continent.trail_sample(p).w < 2.F)
                continue;
            glm::vec3 const base{p.x, sample->height, p.y};

            bool const rock =
                highland || (alpine && (bank_distance < .95F || sample->normal.y < .68F ||
                                        seed > density * cover));
            if (!rock && sample->normal.y < .8F)
                continue;
            if (rock && (trunks_only || stride > 1))
                continue;
            auto const kind = rock  ? LandscapeSite::Kind::Rock
                              : dry ? LandscapeSite::Kind::Sandstone
                                    : LandscapeSite::Kind::Tree;
            float const scale =
                alpine ? .48F + .32F * b
                       : (island ? .69F : LandscapeSite::oak_scale) + LandscapeSite::variation * b;
            if (visit(LandscapeSite{kind, base, sample->normal, a, b, seed, cover, scale, alpine,
                                    highland, wooded},
                      bank_distance))
                return true;
        }
    return false;
}

template <class Visitor>
bool visit_forest(Continent const &continent, GroundBounds query, Visitor visit)
{
    // Query only cells whose trunks can overlap the swept footprint, including
    // trees rooted in an adjacent chunk. The crown does not block movement.
    auto const map = continent.bounds();
    float const side = continent.chunk_size();
    constexpr float margin = LandscapeSite::max_radius;
    GroundBounds const roots{glm::max(query.min - margin, map.min),
                             glm::min(query.max + margin, map.max)};
    if (glm::any(glm::greaterThan(roots.min, roots.max)))
        return false;
    auto const lo = glm::ivec2(glm::floor((roots.min - map.min) / side));
    auto const hi =
        glm::min(continent.chunk_count() - 1, glm::ivec2(glm::floor((roots.max - map.min) / side)));
    for (int z = lo.y; z <= hi.y; ++z)
        for (int x = lo.x; x <= hi.x; ++x) {
            auto const origin = map.min + glm::vec2{x, z} * side;
            if (visit_landscape(continent, {origin, glm::min(origin + side, map.max)}, roots, 1,
                                true,
                                [&](LandscapeSite const &site, float) { return visit(site); }))
                return true;
        }
    return false;
}

inline glm::vec3 trunk_position(ContinentBlock const &block)
{
    auto const center = (block.min + block.max) * .5F;
    return {center.x, block.min.y, center.z};
}

inline float trunk_yaw(glm::vec3 p)
{
    return ground_noise({p.x, p.z}, 4096) * 2.F * std::numbers::pi_v<float>;
}
} // namespace lc1
