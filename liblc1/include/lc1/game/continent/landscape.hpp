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
    bool alpine, highland;
    TreeSpecies species;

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

inline float river_distance(River const &river, glm::vec2 point)
{
    auto const axis = river.to - river.from;
    auto const t = std::clamp(glm::dot(point - river.from, axis) / glm::dot(axis, axis), 0.F, 1.F);
    return glm::distance(point, river.from + t * axis);
}

// Regional rivers and lakes use the water-depth atlas instead of river segments.
inline bool near_regional_water(Continent const &continent, glm::vec2 point)
{
    constexpr glm::vec2 dx{6, 0}, dz{0, 6};
    return continent.geography(point - dx).y > 0 || continent.geography(point + dx).y > 0 ||
           continent.geography(point - dz).y > 0 || continent.geography(point + dz).y > 0;
}

inline bool landscape_road(Continent const &continent, glm::vec2 point)
{
    return std::ranges::any_of(continent.chunk_at(point).roads, [&](auto index) {
        auto const &road = continent.roads()[index];
        return road.contains(point, LandscapeSite::road_clearance(road.width) - road.width * .5F);
    });
}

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
            if (watershed && (type == RegionType::Plain || type == RegionType::Forest)) {
                for (auto const &r : continent.rivers()) {
                    auto const distance = river_distance(r, p);
                    alpine |= type == RegionType::Plain && r.elevations.x > 0 && distance < 18.F;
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
                landscape_road(continent, p))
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
            auto species = TreeSpecies::Oak;
            if (kind == LandscapeSite::Kind::Tree) {
                // A shared local preference creates groves with mixed edges.
                float const grove = .7F * ground_noise(p / 38.F + glm::vec2{43, 29}, 4096) +
                                    .3F * ground_noise(p, 4096);
                if (island)
                    species = TreeSpecies::Pine;
                else if (type == RegionType::Taiga)
                    species = grove < .27F   ? TreeSpecies::Birch
                              : grove < .57F ? TreeSpecies::Spruce
                                             : TreeSpecies::Pine;
                else if (bank_distance < 4.F || near_regional_water(continent, p))
                    species = TreeSpecies::Willow;
                else if (alpine)
                    species = grove < .5F ? TreeSpecies::Spruce : TreeSpecies::Birch;
                else if (grove > .57F)
                    species = TreeSpecies::Birch;
            }
            if (visit(LandscapeSite{kind, base, sample->normal, a, b, seed, cover, scale, alpine,
                                    highland, species},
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

inline bool clear_ground(Continent const &continent, glm::vec2 point, float building_margin)
{
    auto const &chunk = continent.chunk_at(point);
    return std::ranges::none_of(chunk.blocks,
                                [&](auto index) {
                                    auto const &block = continent.blocks()[index];
                                    return point.x >= block.min.x - building_margin &&
                                           point.x <= block.max.x + building_margin &&
                                           point.y >= block.min.z - building_margin &&
                                           point.y <= block.max.z + building_margin;
                                }) &&
           std::ranges::none_of(chunk.patches, [&](auto index) {
               auto const &patch = continent.patches()[index];
               return patch.surface != ContinentSurface::Grass &&
                      glm::all(glm::greaterThanEqual(point, patch.bounds.min)) &&
                      glm::all(glm::lessThanEqual(point, patch.bounds.max));
           });
}

enum class Understory { Hazel, Fern, Juniper, Sage, Reed, Broom };

template <class Visitor>
void visit_understory(Continent const &continent, GroundBounds bounds, Visitor visit)
{
    // Anchor the jittered grid to the world so splitting a page never moves a plant.
    constexpr float spacing = 5.5F;
    auto const from = glm::ivec2(glm::floor(bounds.min / spacing));
    auto const to = glm::ivec2(glm::ceil(bounds.max / spacing));
    for (int z = from.y; z < to.y; ++z)
        for (int x = from.x; x < to.x; ++x) {
            glm::vec2 const cell{x, z};
            glm::vec2 const jitter{ground_noise(cell, 4096),
                                   ground_noise(cell + glm::vec2{59, 173}, 4096)};
            auto const p = (cell + .08F + .84F * jitter) * spacing;
            if (glm::any(glm::lessThan(p, bounds.min)) ||
                glm::any(glm::greaterThanEqual(p, bounds.max)))
                continue;
            auto const *region = continent.region_at(p);
            if (!region || !region->walkable() || continent.geography(p).y > 0 ||
                continent.location_at(p) || landscape_road(continent, p) ||
                continent.trail_sample(p).w < 2.F || !clear_ground(continent, p, 1.F))
                continue;
            float bank = std::numeric_limits<float>::max();
            for (auto const &river : continent.rivers())
                bank = std::min(bank, river_distance(river, p) - river.radius);
            auto const ground = continent.exterior(p).value();
            if (bank < 0 || ground.height < 0 || ground.normal.y < .85F)
                continue;

            auto const type = region->type;
            bool const wet = bank < 3.F || near_regional_water(continent, p);
            bool const cold = type == RegionType::Highlands || type == RegionType::Tundra;
            bool const dry = type == RegionType::Wasteland;
            bool const forest = type == RegionType::Forest || type == RegionType::Taiga;
            float const patch = ground_noise(p / 21.F + glm::vec2{53, 81}, 4096);
            float const density = wet ? .85F : dry || cold ? .32F : forest ? .72F : .46F;
            float const cover = density * (.2F + 1.6F * patch) *
                                (1.F - glm::smoothstep(155.F, 260.F, ground.height));
            if (ground_noise(cell + glm::vec2{113, 239}, 4096) >= cover)
                continue;

            float const moisture = ground_noise(p / 34.F + glm::vec2{17, 39}, 4096);
            Understory kind;
            if (wet)
                kind = Understory::Reed;
            else if (cold)
                kind = Understory::Juniper;
            else if (dry)
                kind = Understory::Sage;
            else if (forest)
                kind = moisture > .52F             ? Understory::Fern
                       : type == RegionType::Taiga ? Understory::Juniper
                                                   : Understory::Hazel;
            else if (type == RegionType::Archipelago)
                kind = moisture < .35F ? Understory::Sage : Understory::Broom;
            else
                kind = moisture > .66F ? Understory::Hazel : Understory::Broom;
            float const scale =
                (.68F + .6F * ground_noise(cell + glm::vec2{11, 97}, 4096)) * (cold ? .7F : 1.F);
            auto const root = glm::vec3{p.x, ground.height - .04F * scale, p.y};
            visit(kind, root, trunk_yaw(root), scale);
        }
}
} // namespace lc1
