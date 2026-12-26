#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/terrain/terrain.hpp"

#include "lc1/error.hpp"
#include "lc1/game/physics/world-collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <ranges>
#include <unordered_set>
#include <utility>

namespace lc1 {
namespace {

bool finite(glm::vec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

glm::vec3 terrain_normal(float dx, float dz)
{
    return glm::normalize(glm::vec3{-dx, 1.0F, -dz});
}

bool valid(GroundBounds bounds)
{
    return finite(bounds.min) && finite(bounds.max) && bounds.min.x < bounds.max.x &&
           bounds.min.y < bounds.max.y;
}

bool contains(GroundBounds bounds, glm::vec2 point)
{
    return glm::all(glm::greaterThanEqual(point, bounds.min)) &&
           glm::all(glm::lessThan(point, bounds.max));
}

template <typename T, typename Id> T const *find_id(std::vector<T> const &items, Id id)
{
    auto const found = std::ranges::find(items, id, &T::id);
    return found == items.end() ? nullptr : &*found;
}

template <typename T> void validate_ids(std::vector<T> const &items)
{
    std::unordered_set<std::uint32_t> ids;
    for (auto const &item : items) {
        auto const id = static_cast<std::uint32_t>(item.id);
        if (id == 0 || item.name.empty() || !ids.insert(id).second)
            throw Error(
                "world map IDs must be nonzero and unique within each category, with names");
    }
}

} // namespace

float Road::length() const
{
    float result = 0.0F;
    for (std::size_t i = 1; i < points.size(); ++i)
        result += glm::distance(points[i - 1], points[i]);
    return result;
}

bool Road::contains(glm::vec2 position, float clearance) const
{
    if (!finite(position) || !std::isfinite(clearance) || clearance < 0.0F)
        return false;
    float const radius = width * 0.5F + clearance;
    for (std::size_t i = 1; i < points.size(); ++i) {
        glm::vec2 const start = points[i - 1];
        glm::vec2 const delta = points[i] - start;
        float const squared_length = glm::dot(delta, delta);
        if (squared_length <= 0.0F)
            continue;
        float const time =
            glm::clamp(glm::dot(position - start, delta) / squared_length, 0.0F, 1.0F);
        if (glm::distance(position, start + time * delta) <= radius)
            return true;
    }
    return false;
}

void Continent::validate_identity(ContinentIdentity const &identity)
{
    if (identity.id != "present" && identity.id != "prototype")
        throw Error("unknown continent id {}", identity.id);
    if (identity.version != (identity.id == "present" ? present_continent_version : 1U))
        throw Error("unsupported continent {} version {}", identity.id, identity.version);
}

Continent Continent::load(ContinentIdentity const &identity,
                          std::filesystem::path const &server_root,
                          std::span<ContinentBlock const> spawn_blocks)
{
    validate_identity(identity);
    return identity.id == "present" ? make_present(server_root, spawn_blocks)
                                    : make_prototype(spawn_blocks);
}

Continent::Continent(ContinentData data, std::span<ContinentBlock const> spawn_blocks)
    : data_(std::move(data))
{
    data_.blocks.reserve(data_.blocks.size() + spawn_blocks.size());
    for (auto block : spawn_blocks) {
        block.min += data_.spawn;
        block.max += data_.spawn;
        data_.blocks.push_back(block);
    }
    if (!finite(data_.origin) || !std::isfinite(data_.tile_size) || data_.tile_size <= 0.0F ||
        data_.tiles.empty() || data_.tiles.front().empty())
        throw Error("invalid continent grid");
    validate_ids(data_.regions);
    validate_ids(data_.locations);
    validate_ids(data_.roads);
    for (auto const &area : data_.regions) {
        if (area.type < RegionType::Plain || area.type > RegionType::Sea)
            throw Error("unknown continent region type");
    }
    walkable_tiles_.reserve(rows() * columns());
    for (auto const &row : data_.tiles) {
        if (row.size() != columns())
            throw Error("continent tile rows must have equal widths");
        for (auto const &tile : row) {
            auto const *area = region(tile.region);
            if (!area)
                throw Error("continent tile references an unknown region");
            walkable_tiles_.push_back(area->walkable());
        }
    }
    if (!data_.pilgrim_path.empty()) {
        auto const a = data_.pilgrim_path.front();
        trail_bounds_.min = trail_bounds_.max = glm::vec2{a.x, a.z};
        for (std::size_t i = 0; i < data_.pilgrim_path.size(); ++i) {
            auto const p = data_.pilgrim_path[i];
            glm::vec2 const point{p.x, p.z};
            if (!finite(p) ||
                (i && p.x == data_.pilgrim_path[i - 1].x && p.z == data_.pilgrim_path[i - 1].z))
                throw Error("invalid trail vertex {}", i);
            trail_bounds_.min = glm::min(trail_bounds_.min, point - 8.F);
            trail_bounds_.max = glm::max(trail_bounds_.max, point + 8.F);
        }
    }
    if (!(data_.minimum_support > 0 && data_.minimum_support <= 1))
        throw Error("invalid foundation support threshold");
    for (auto const &f : data_.foundations)
        if (!valid(f.bounds) || !std::isfinite(f.bottom))
            throw Error("invalid building foundation");
    for (auto const &r : data_.rivers)
        if (!finite(r.from) || !finite(r.to) || r.from == r.to || !std::isfinite(r.radius) ||
            !std::isfinite(r.depth) || r.radius <= 0 || r.depth <= 0 || !finite(r.elevations) ||
            r.elevations.x < r.elevations.y || !std::isfinite(r.spring_flow) || r.spring_flow < 0 ||
            !std::isfinite(r.spring_radius) || r.spring_radius < 0 || r.spring_radius > r.radius ||
            glm::any(glm::lessThan(r.from, bounds().min)) ||
            glm::any(glm::greaterThanEqual(r.from, bounds().max)))
            throw Error("invalid river");
    for (auto const &tunnel : data_.tunnels)
        if (!finite(tunnel.from) || !finite(tunnel.to) || !std::isfinite(tunnel.radius) ||
            tunnel.radius <= 0)
            throw Error("invalid terrain tunnel");
    for (auto const &hill : data_.hills)
        if (!finite(hill.center) || !std::isfinite(hill.radius) || hill.radius <= 0 ||
            !std::isfinite(hill.peak) || hill.peak <= 0 || (hill.end && !finite(*hill.end)) ||
            !(hill.crest >= 0 && hill.crest < hill.radius) ||
            !(hill.ruggedness >= 0 && hill.ruggedness <= 1) ||
            !(hill.erosion_scale >= 0 && std::isfinite(hill.erosion_scale)))
            throw Error("invalid terrain hill");
    if (!valid(bounds()) || !finite(data_.spawn))
        throw Error("invalid continent bounds or spawn");
    chunk_count_ = {(columns() + chunk_tiles - 1) / chunk_tiles,
                    (rows() + chunk_tiles - 1) / chunk_tiles};
    chunks_.resize(chunk_count_.x * chunk_count_.y);
    // Shared corner samples affect the chunks on both sides of a boundary.
    for (std::size_t z = 0; z < rows(); ++z)
        for (std::size_t x = 0; x < columns(); ++x) {
            auto const &tile = data_.tiles[z][x];
            if (tile.water_depth > 0)
                water_tiles_.emplace_back(x, z);
            if (tile.elevation == 0 && tile.water_depth == 0)
                continue;
            for (auto j = (z ? z - 1 : 0) / chunk_tiles; j <= z / chunk_tiles; ++j)
                for (auto i = (x ? x - 1 : 0) / chunk_tiles; i <= x / chunk_tiles; ++i) {
                    auto &chunk = chunks_[j * chunk_count_.x + i];
                    chunk.elevated = true;
                    chunk.inland_water |= tile.water_depth > 0;
                }
        }
    for (std::size_t i = 0; i < data_.foundations.size(); ++i) {
        auto const &foundation = data_.foundations[i];
        if (foundation.appearance.model.empty())
            continue;
        // One owner even when the walls and eaves cross several chunks.
        auto const cell = chunk_cell((foundation.bounds.min + foundation.bounds.max) * .5F);
        chunks_[cell.y * chunk_count_.x + cell.x].buildings.push_back(
            static_cast<std::uint32_t>(i + 1));
    }
    auto insert = [&](auto member, std::size_t index, glm::vec2 low, glm::vec2 high) {
        auto const a = chunk_cell(low);
        auto const b = chunk_cell(high);
        for (int z = a.y; z <= b.y; ++z)
            for (int x = a.x; x <= b.x; ++x)
                (chunks_[z * chunk_count_.x + x].*member).push_back(index);
    };
    for (std::size_t i = 0; i < data_.hills.size(); ++i) {
        auto const &h = data_.hills[i];
        auto const end = h.end.value_or(h.center);
        insert(&Chunk::hills, i, glm::min(h.center, end) - h.radius,
               glm::max(h.center, end) + h.radius);
    }
    for (std::size_t i = 0; i < data_.rivers.size(); ++i) {
        auto const &r = data_.rivers[i];
        auto const radius = std::max(r.radius, r.valley_radius());
        insert(&Chunk::rivers, i, glm::min(r.from, r.to) - radius, glm::max(r.from, r.to) + radius);
    }
    auto const spawn_height = ground_height({data_.spawn.x, data_.spawn.z});
    if (!spawn_height || std::abs(*spawn_height - data_.spawn.y) > 0.001F)
        throw Error("spawn is outside walkable terrain or not on the ground surface");
    for (std::size_t i = 0; i < data_.patches.size(); ++i) {
        auto const &patch = data_.patches[i];
        if (!valid(patch.bounds))
            throw Error("invalid continent ground patch");
        insert(&Chunk::patches, i, patch.bounds.min, patch.bounds.max);
    }
    for (std::size_t index = 0; index < data_.blocks.size(); ++index) {
        auto const &block = data_.blocks[index];
        if (block.building > data_.foundations.size() || !finite(block.min) || !finite(block.max) ||
            glm::any(glm::greaterThanEqual(block.min, block.max)))
            throw Error("invalid continent block");
        if (block.shape < BlockShape::Box || block.shape > BlockShape::TreeCrown ||
            (block.shape != BlockShape::Box && block.walkable_top))
            throw Error("invalid continent block shape or walkable shaped block");
        // A metre of margin also covers the exclusion zone for vegetation.
        insert(&Chunk::blocks, index, glm::vec2(block.min.x, block.min.z) - 1.F,
               glm::vec2(block.max.x, block.max.z) + 1.F);
        if (!block.solid && !block.walkable_top)
            continue;
        collision_blocks_.push_back(index);
        // Include neighbouring tiles so a short sweep needs just one ordered list.
        auto tile = [&](glm::vec3 point) {
            return glm::ivec2(
                glm::clamp(glm::floor((glm::vec2{point.x, point.z} - data_.origin) / tile_size()),
                           glm::vec2{0}, glm::vec2{columns() - 1, rows() - 1}));
        };
        auto const first = glm::max(tile(block.min) - 1, glm::ivec2{0});
        auto const last = glm::min(tile(block.max) + 1, glm::ivec2{columns() - 1, rows() - 1});
        for (int z = first.y; z <= last.y; ++z)
            for (int x = first.x; x <= last.x; ++x)
                blocks_by_tile_[z * columns() + x].push_back(index);
    }
    for (auto const &[index, place] : std::views::enumerate(data_.locations)) {
        if (!valid(place.bounds) || glm::any(glm::lessThan(place.bounds.min, bounds().min)) ||
            glm::any(glm::greaterThan(place.bounds.max, bounds().max)) || !finite(place.entrance) ||
            glm::any(glm::lessThan(place.entrance, place.bounds.min)) ||
            glm::any(glm::greaterThan(place.entrance, place.bounds.max)) || !region(place.region) ||
            region_at(place.entrance) != region(place.region) || place.type < LocationType::City ||
            place.type > LocationType::Wilderness)
            throw Error("invalid location layout or obstructed entrance: {}", place.name);
        insert(&Chunk::locations, index, place.bounds.min, place.bounds.max);
    }
    for (auto const &[index, path] : std::views::enumerate(data_.roads)) {
        auto const *from = location(path.from);
        auto const *to = location(path.to);
        if (!from || !to || from == to || !std::isfinite(path.width) || path.width <= 0.0F ||
            path.points.size() < 2 || path.points.front() != from->entrance ||
            path.points.back() != to->entrance)
            throw Error("invalid road endpoints or width: {}", path.name);
        auto low = path.points.front(), high = low;
        for (auto point : path.points) {
            if (!finite(point))
                throw Error("road leaves passable ground: {} at ({}, {})", path.name, point.x,
                            point.y);
            low = glm::min(low, point);
            high = glm::max(high, point);
        }
        auto const margin = LandscapeSite::road_clearance(path.width);
        insert(&Chunk::roads, index, low - margin, high + margin);
    }
    // Collision visits procedural trees, which need all settlement and road exclusions.
    for (auto const &place : data_.locations) {
        auto const entrance_height = ground_height(place.entrance);
        if (!entrance_height ||
            !WorldCollision{*this}.can_stand({place.entrance.x, *entrance_height, place.entrance.y},
                                             0.3F, 1.8F))
            throw Error("invalid location layout or obstructed entrance: {}", place.name);
    }
    for (auto const &path : data_.roads) {
        // Conservative square clearance guarantees the full road width is on passable
        // ground, including bends. There are no bridges or tunnels in this ground layer.
        float const half_width = path.width * 0.5F;
        for (std::size_t i = 0; i < path.points.size(); ++i) {
            auto const point = path.points[i];
            if (!WorldCollision{*this}.can_stand({point.x, 0, point.y}, half_width, 1.8F))
                throw Error("road leaves passable ground: {} at ({}, {})", path.name, point.x,
                            point.y);
            if (i == 0)
                continue;
            glm::vec2 const delta = point - path.points[i - 1];
            if (!finite(delta) || glm::length(delta) < 0.001F)
                throw Error("road has a degenerate segment: {}", path.name);
            auto const previous = path.points[i - 1];
            auto const reached =
                WorldCollision{*this}.move({previous.x, 0, previous.y}, delta, half_width, 1.8F);
            if (glm::distance(glm::vec2{reached.x, reached.z}, point) > 0.001F)
                throw Error("road crosses an obstacle: {} at ({}, {})", path.name, reached.x,
                            reached.z);
        }
    }
}

Region const *Continent::region(RegionId id) const
{
    return find_id(data_.regions, id);
}

Location const *Continent::location(LocationId id) const
{
    return find_id(data_.locations, id);
}

Road const *Continent::road(RoadId id) const
{
    return find_id(data_.roads, id);
}

Region const *Continent::region_at(glm::vec2 position) const
{
    auto const tile = tile_at(position);
    return tile ? region(tile->region) : nullptr;
}

Location const *Continent::location_at(glm::vec2 position) const
{
    if (!finite(position))
        return nullptr;
    // Overlapping sites select the most local footprint; equal sizes keep author order.
    Location const *result = nullptr;
    float smallest_area = std::numeric_limits<float>::infinity();
    for (auto index : chunk_at(position).locations) {
        auto const &place = data_.locations[index];
        auto const size = place.bounds.max - place.bounds.min;
        float const area = size.x * size.y;
        if (contains(place.bounds, position) && area < smallest_area) {
            result = &place;
            smallest_area = area;
        }
    }
    return result;
}

Road const *Continent::road_at(glm::vec2 position) const
{
    if (!finite(position))
        return nullptr;
    // Intersections return the first authored road. Use roads_from for graph adjacency.
    for (auto index : chunk_at(position).roads) {
        auto const &path = data_.roads[index];
        if (path.contains(position))
            return &path;
    }
    return nullptr;
}

std::vector<RoadId> Continent::roads_from(LocationId id) const
{
    std::vector<RoadId> result;
    for (auto const &path : data_.roads) {
        if (path.from == id || path.to == id)
            result.push_back(path.id);
    }
    return result;
}

GroundBounds Continent::bounds() const
{
    return {data_.origin,
            data_.origin +
                glm::vec2{static_cast<float>(columns()), static_cast<float>(rows())} * tile_size()};
}

std::optional<TileData> Continent::tile_at(glm::vec2 position) const
{
    auto const area = bounds();
    if (!finite(position) || glm::any(glm::lessThan(position, area.min)) ||
        glm::any(glm::greaterThanEqual(position, area.max)))
        return std::nullopt;
    glm::vec2 const grid = (position - area.min) / tile_size();
    // Subtraction can round a point just below max up to the grid extent.
    auto const x = std::min(static_cast<std::size_t>(grid.x), columns() - 1);
    auto const z = std::min(static_cast<std::size_t>(grid.y), rows() - 1);
    return data_.tiles[z][x];
}

int Continent::water_index(glm::ivec2 tile) const
{
    auto const it = std::ranges::lower_bound(
        water_tiles_, tile, [](auto a, auto b) { return a.y < b.y || (a.y == b.y && a.x < b.x); });
    return it != water_tiles_.end() && *it == tile ? int(it - water_tiles_.begin()) : -1;
}

glm::vec2 Continent::geography(glm::vec2 point) const
{
    auto const p = glm::clamp((point - data_.origin) / tile_size(), glm::vec2{0},
                              glm::vec2{columns() - 1, rows() - 1});
    auto const x = static_cast<std::size_t>(p.x), z = static_cast<std::size_t>(p.y);
    auto const next = std::min(x + 1, columns() - 1);
    auto const row = [&](std::size_t j) {
        auto const &tiles = data_.tiles[j];
        return glm::mix(glm::vec2{tiles[x].elevation, tiles[x].water_depth},
                        glm::vec2{tiles[next].elevation, tiles[next].water_depth}, p.x - x);
    };
    return glm::mix(row(z), row(std::min(z + 1, rows() - 1)), p.y - z);
}

bool Continent::touches_elevation(GroundBounds bounds) const
{
    auto const first = chunk_cell(bounds.min), last = chunk_cell(bounds.max);
    for (int z = first.y; z <= last.y; ++z)
        for (int x = first.x; x <= last.x; ++x)
            if (chunks_[z * chunk_count_.x + x].elevated)
                return true;
    return false;
}

bool Continent::touches_trail(GroundBounds area) const
{
    return !data_.pilgrim_path.empty() &&
           glm::all(glm::greaterThanEqual(area.max, trail_bounds_.min)) &&
           glm::all(glm::lessThanEqual(area.min, trail_bounds_.max));
}

glm::vec4 Continent::trail_sample(glm::vec2 point) const
{
    glm::vec4 best{0, 0, 0, 8};
    if (!touches_trail({point, point}))
        return best;
    for (std::size_t i = 1; i < data_.pilgrim_path.size(); ++i) {
        auto const a = data_.pilgrim_path[i - 1], b = data_.pilgrim_path[i];
        if (point.x < std::min(a.x, b.x) - best.w || point.x > std::max(a.x, b.x) + best.w ||
            point.y < std::min(a.z, b.z) - best.w || point.y > std::max(a.z, b.z) + best.w)
            continue;
        glm::vec2 const delta{b.x - a.x, b.z - a.z};
        auto const offset = point - glm::vec2{a.x, a.z};
        float const t = std::clamp(glm::dot(offset, delta) / glm::dot(delta, delta), 0.F, 1.F);
        float const d = glm::length(offset - delta * t);
        if (d < best.w)
            best = {glm::mix(a, b, t), d};
    }
    return best;
}

bool Continent::touches_river(GroundBounds area) const
{
    auto intersects = [&](River const &r) {
        return std::max(r.from.x, r.to.x) + r.radius > area.min.x &&
               std::min(r.from.x, r.to.x) - r.radius < area.max.x &&
               std::max(r.from.y, r.to.y) + r.radius > area.min.y &&
               std::min(r.from.y, r.to.y) - r.radius < area.max.y;
    };
    auto const &chunk = chunk_at(area.min);
    if (&chunk != &chunk_at(area.max))
        return std::ranges::any_of(data_.rivers, intersects);
    return std::ranges::any_of(chunk.rivers, [&](auto i) { return intersects(data_.rivers[i]); });
}

std::optional<GroundSample> Continent::exterior(glm::vec2 position) const
{
    GroundBounds const area = bounds();
    if (!finite(position) || glm::any(glm::lessThan(position, area.min)) ||
        glm::any(glm::greaterThan(position, area.max)))
        return std::nullopt;

    float const height = Terrain::relief(*this, position);
    // A one-sided derivative switches slope abruptly at every atlas sample.
    // Centre the footprint on the vertex, spanning one native height sample.
    float const h = chunk_at(position).elevated ? tile_size() * .5F : Terrain::spacing;
    auto const derivative = [&](glm::vec2 step) {
        return (Terrain::relief(*this, position + step) - Terrain::relief(*this, position - step)) /
               (2 * h);
    };
    float const dx = derivative({h, 0}), dz = derivative({0, h});
    return GroundSample{height, terrain_normal(dx, dz)};
}

std::optional<float> Continent::ground_height(glm::vec2 position) const
{
    auto const area = region_at(position);
    if (!area || !area->walkable())
        return std::nullopt;
    auto const sample = exterior(position);
    return sample ? std::optional<float>{sample->height} : std::nullopt;
}

} // namespace lc1

namespace lc1 {

bool Region::walkable() const
{
    return type != RegionType::Sea && type != RegionType::Mountain;
}

ContinentIdentity const &Continent::identity() const
{
    return data_.identity;
}

float Continent::tile_size() const
{
    return data_.tile_size;
}

glm::ivec2 Continent::chunk_cell(glm::vec2 point) const
{
    // Exterior normals also sample just beyond the last row and column.
    return glm::ivec2(glm::clamp((point - data_.origin) / chunk_size(), glm::vec2(0),
                                 glm::vec2(chunk_count_ - 1)));
}

Continent::Chunk const &Continent::chunk_at(glm::vec2 position) const
{
    auto const cell = chunk_cell(position);
    return chunks_[cell.y * chunk_count_.x + cell.x];
}

std::size_t Continent::columns() const
{
    return data_.tiles.front().size();
}

std::size_t Continent::rows() const
{
    return data_.tiles.size();
}

glm::vec3 Continent::spawn() const
{
    return data_.spawn;
}

bool Continent::terrain_walkable(std::size_t column, std::size_t row) const
{
    return column < columns() && row < rows() && walkable_tiles_[row * columns() + column];
}

std::span<GroundPatch const> Continent::patches() const
{
    return data_.patches;
}

std::span<ContinentBlock const> Continent::blocks() const
{
    return data_.blocks;
}

std::span<std::size_t const> Continent::collision_candidates(glm::vec2 center, float radius) const
{
    if (radius > tile_size() * 0.5F || glm::any(glm::lessThan(center, data_.origin)) ||
        glm::any(glm::greaterThanEqual(center, bounds().max)))
        return collision_blocks_;
    auto const cell = glm::floor((center - data_.origin) / tile_size());
    auto const index = std::min(static_cast<std::size_t>(cell.y), rows() - 1) * columns() +
                       std::min(static_cast<std::size_t>(cell.x), columns() - 1);
    auto const it = blocks_by_tile_.find(index);
    if (it == blocks_by_tile_.end())
        return {};
    return it->second;
}

std::span<Region const> Continent::regions() const
{
    return data_.regions;
}

std::span<Location const> Continent::locations() const
{
    return data_.locations;
}

std::span<Road const> Continent::roads() const
{
    return data_.roads;
}

} // namespace lc1
