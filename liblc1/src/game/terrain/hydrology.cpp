#include "lc1/game/terrain/hydrology.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/terrain/swe.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>
#include <unordered_set>

namespace lc1 {
namespace {
constexpr float grid = Terrain::spacing;
constexpr float max_speed = 4.F;
constexpr float area = grid * grid;
constexpr int sky = std::numeric_limits<int>::max();
constexpr float basin_side = 64;
constexpr double tile_area = basin_side * basin_side;
constexpr double seconds_per_day = 86400;

// Saturation vapour pressure relative to 20 °C (Tetens). The calibrated
// reference rates include the transfer coefficient for each surface.
double saturation_ratio(double temperature)
{
    auto const t = std::clamp(temperature, -60., 60.);
    return std::exp(17.27 * (t / (t + 237.3) - 20. / 257.3));
}

constexpr std::uint64_t second = 1'000'000'000;
constexpr glm::ivec3 sides[] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};

bool before(glm::ivec3 a, glm::ivec3 b)
{
    if (a.x != b.x)
        return a.x < b.x;
    if (a.z != b.z)
        return a.z < b.z;
    return a.y < b.y;
}

} // namespace

WaterStencil::WaterStencil(Continent const &land, glm::vec2 point)
{
    auto const limit = glm::ivec2(land.columns() - 1, land.rows() - 1);
    auto const p =
        glm::clamp((point - land.bounds().min) / land.tile_size(), glm::vec2{0}, glm::vec2(limit));
    auto const f = glm::fract(p);
    weights = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
    for (int i = 0; i < 4; ++i)
        indices[i] =
            weights[i] > 0
                ? land.water_index(glm::min(glm::ivec2(p) + glm::ivec2(i & 1, i >> 1), limit))
                : -1;
}

glm::vec3 WaterStencil::sample(std::span<RegionalWater const> water) const
{
    glm::vec3 value{};
    for (int i = 0; i < 4; ++i)
        if (indices[i] >= 0) {
            auto const &s = water[indices[i]];
            value += glm::vec3(s.depth_mm, s.x_cm_s, s.z_cm_s) * weights[i];
        }
    return value * glm::vec3{.001F, .01F, .01F};
}

float WaterSurface::depth_at(Continent const &land, glm::vec3 point) const
{
    float const local = depth_at(point);
    if (regional.empty())
        return local;
    glm::vec2 const p{point.x, point.z};
    float const depth = WaterStencil{land, p}.sample(regional).x;
    float const bed = land.geography(p).x;
    return std::max(local, std::clamp(bed + depth - point.y, 0.F, depth));
}

float WaterSurface::depth_at(glm::vec3 p) const
{
    auto const x = std::round(p.x / grid), z = std::round(p.z / grid);
    auto it = std::ranges::lower_bound(columns, x, {}, &WaterColumn::x);
    for (; it != columns.end() && it->x == x; ++it)
        if (it->z == z && p.y >= it->y * grid - grid && p.y < it->y * grid + it->depth)
            return it->y * grid + it->depth - p.y;
    return 0;
}

// All air samples reachable vertically form one communicating column.
// Intervals at identical XZ can be separated by any number of solid layers.
Hydrology::Span Hydrology::interval(Continent const &land, Terrain const &terrain, glm::ivec3 p)
{
    if (auto it = spans_.find(p); it != spans_.end())
        return it->second;
    glm::vec2 const xz = glm::vec2(p.x, p.z) * grid;
    auto const bounds = land.bounds();
    auto solid = [&](int y) { return terrain.sample(land, {p.x, y, p.z}).density < 0; };
    if (glm::any(glm::lessThan(xz, bounds.min)) ||
        glm::any(glm::greaterThanEqual(xz, bounds.max)) || solid(p.y))
        return spans_[p] = {p.y, p.y};
    int const base = int(std::ceil(Terrain::relief(land, xz) / grid));
    int top = base;
    if (auto i = edited_top_.find({p.x, p.z}); i != edited_top_.end())
        top = std::max(top, i->second);
    int low = p.y, high = p.y + 1;
    while (!solid(low - 1))
        --low;
    while (high <= top && !solid(high))
        ++high;
    Span const span{low, high > top ? sky : high,
                    high > top && low == base && !reaches_.empty() && land.geography(xz).y > 0};
    for (int y = low; y < high; ++y)
        spans_[{p.x, y, p.z}] = span;
    return span;
}

void Hydrology::load(Continent const &land, Terrain const &terrain, WaterState const &saved,
                     HydrologySettings settings, WeatherSettings weather, WorldSettings clock)
{
    *this = Hydrology{};
    settings_ = settings;
    weather_ = weather;
    clock_ = clock;
    auto const bounds = land.bounds();
    auto const size = glm::ivec2(glm::ceil((bounds.max - bounds.min) / basin_side));
    width_ = size.x;
    for (int z = 0; z < size.y; ++z)
        for (int x = 0; x < size.x; ++x) {
            auto const p = bounds.min + (glm::vec2(x, z) + 0.5F) * basin_side;
            auto const region = land.region_at(glm::min(p, bounds.max - glm::vec2(0.01F)));
            bool const ocean = region && region->type == RegionType::Sea;
            basins_.push_back({ocean ? -1.F : Terrain::relief(land, p), ocean ? -2 : -1, {}});
        }
    for (int i = 0; i < int(basins_.size()); ++i) {
        auto &b = basins_[i];
        if (b.outlet == -2)
            continue;
        float lowest = b.elevation;
        for (auto d : sides) {
            int x = i % width_ + d.x, z = i / width_ + d.z;
            if (x < 0 || x >= width_ || z < 0 || z >= size.y)
                continue;
            int j = z * width_ + x;
            if (basins_[j].elevation < lowest) {
                b.outlet = j;
                lowest = basins_[j].elevation;
            }
        }
    }
    // Outlets strictly descend. A terminal reservoir represents runoff
    // spread over its catchment, not a single 64 m tile.
    for (auto const &basin : basins_) {
        int sink = basin.outlet;
        if (sink < 0)
            continue;
        while (basins_[sink].outlet >= 0)
            sink = basins_[sink].outlet;
        ++basins_[sink].upstream_tiles;
    }
    // The atlas defines the initial water volume and the sparse graph. Build
    // each shared face once. Only coastal outlets exchange with sea level.
    reach_size_ = land.tile_size();
    auto const tiles = land.water_tiles();
    if (!saved.regional_depths.empty() && saved.regional_depths.size() != tiles.size())
        throw Error("regional water does not match the map");
    reaches_.reserve(tiles.size());
    faces_.reserve(2 * tiles.size());
    for (int i = 0; i < int(tiles.size()); ++i) {
        auto const offset = glm::vec2(tiles[i]) * land.tile_size();
        auto const tile = *land.tile_at(bounds.min + offset);
        auto const cell = glm::ivec2(offset / basin_side);
        int const basin = cell.y * width_ + cell.x;
        ++basins_[basin].water_tiles;
        double const depth =
            saved.regional_depths.empty() ? tile.water_depth : saved.regional_depths[i];
        if (!std::isfinite(depth) || depth < 0)
            throw Error("invalid regional water depth");
        reaches_.push_back({tile.elevation, depth, basin});
    }
    for (int i = 0; i < int(tiles.size()); ++i) {
        for (auto d : sides) {
            glm::ivec2 const direction{d.x, d.z};
            auto const adjacent = tiles[i] + direction;
            int const j = land.water_index(adjacent);
            if (j >= 0) {
                if (i < j)
                    faces_.push_back({i, j, direction});
                continue;
            }
            auto const p = glm::vec2(adjacent) * land.tile_size();
            auto const *region = land.region_at(bounds.min + p);
            if (!region || region->type != RegionType::Sea)
                continue;
            // A narrow estuary may share its 64 m catchment with land.
            // Deposit its discharge in the nearest ocean reservoir.
            int ocean = -1;
            auto const cell = glm::ivec2(p / basin_side);
            for (int radius = 0; ocean < 0 && radius < std::max(size.x, size.y); ++radius) {
                for (int z = std::max(0, cell.y - radius);
                     z <= std::min(size.y - 1, cell.y + radius); ++z) {
                    for (int x = std::max(0, cell.x - radius);
                         x <= std::min(size.x - 1, cell.x + radius); ++x) {
                        int const k = z * width_ + x;
                        if (basins_[k].outlet == -2 && !basins_[k].water_tiles) {
                            ocean = k;
                            break;
                        }
                    }
                    if (ocean >= 0)
                        break;
                }
            }
            if (ocean >= 0)
                faces_.push_back({i, ~ocean, direction});
        }
    }
    bool const fresh = saved.runoff.empty();
    if (fresh && (saved.weather_seconds || saved.elapsed_ns || saved.step || saved.vapor ||
                  saved.remainder || !saved.columns.empty() || !saved.reserves.empty() ||
                  !saved.regional_depths.empty()))
        throw Error("missing water catchments");
    step_ = saved.step;
    elapsed_ns_ = saved.elapsed_ns;
    weather_seconds_ = saved.weather_seconds;
    if (!std::isfinite(weather_seconds_) || weather_seconds_ < 0)
        throw Error("invalid weather time");
    update_climate();
    remainder_ = saved.remainder;
    vapor_ = fresh ? basins_.size() * basin_side * basin_side * weather_.initial_vapor_depth
                   : saved.vapor;
    runoff_ = fresh ? std::vector<double>(basins_.size()) : saved.runoff;
    if (runoff_.size() != basins_.size() || !std::isfinite(vapor_) || vapor_ < 0 ||
        !(remainder_ >= 0 && remainder_ < 1) ||
        std::ranges::any_of(runoff_, [](double v) { return !std::isfinite(v) || v < 0; }))
        throw Error("invalid water cycle state");
    for (auto const &r : land.rivers()) {
        if (r.spring_flow <= 0)
            continue;
        glm::ivec2 const p(glm::round(r.from / grid));
        glm::ivec2 const tile((r.from - bounds.min) / basin_side);
        int const basin = tile.y * width_ + tile.x;
        int const bed = int(std::ceil(Terrain::relief(land, glm::vec2(p) * grid) / grid));
        auto &source = springs_.emplace_back(Spring{{p.x, bed, p.y}, basin, r.spring_flow, {}});
        auto &lowest = basins_[basin].lowest_vent;
        lowest = std::min(lowest, bed);
        int const radius = int(std::floor(r.spring_radius / grid));
        for (int x = -radius; x <= radius; ++x)
            for (int z = -radius; z <= radius; ++z) {
                glm::vec2 const offset = glm::vec2{x, z} * grid;
                if (glm::dot(offset, offset) > r.spring_radius * r.spring_radius)
                    continue;
                auto const point = glm::vec2(p) * grid + offset;
                if (glm::any(glm::lessThan(point, bounds.min)) ||
                    glm::any(glm::greaterThanEqual(point, bounds.max)))
                    continue;
                int const floor = int(std::ceil(Terrain::relief(land, point) / grid));
                source.outlets.push_back({p.x + x, floor, p.y + z});
            }
    }
    reserves_ = saved.reserves;
    if (reserves_.empty()) {
        reserves_.resize(basins_.size());
        double const initial =
            weather_.initial_saturated_thickness * weather_.specific_yield * tile_area;
        for (std::size_t i = 0; i < basins_.size(); ++i) {
            auto const &b = basins_[i];
            if (fresh && b.outlet != -2)
                reserves_[i].snow = weather_.initial_snow_depth * tile_area *
                                    glm::smoothstep(215.F, 420.F, b.elevation);
            if (b.lowest_vent == sky)
                continue;
            // LC1T v2–4 included the spring reserve in runoff. Transfer it
            // once, without adding a second initial charge when loading.
            reserves_[i].groundwater = fresh ? initial : std::min(initial, runoff_[i]);
            if (!fresh)
                runoff_[i] -= reserves_[i].groundwater;
        }
    }
    else if (reserves_.size() != basins_.size() ||
             std::ranges::any_of(reserves_, [](auto const &r) {
                 return !std::isfinite(r.snow) || r.snow < 0 || !std::isfinite(r.groundwater) ||
                        r.groundwater < 0;
             }))
        throw Error("invalid groundwater or snow storage");
    if (fresh) {
        // Initial head falls downstream. Only initialization fills a river:
        // subsequent inflow comes from the catchment, even after a diversion.
        for (auto const &r : land.rivers()) {
            auto lo = glm::ivec2(glm::ceil((glm::min(r.from, r.to) - r.radius) / grid));
            auto hi = glm::ivec2(glm::floor((glm::max(r.from, r.to) + r.radius) / grid));
            for (int z = lo.y; z <= hi.y; ++z)
                for (int x = lo.x; x <= hi.x; ++x) {
                    glm::vec2 const pos = glm::vec2(x, z) * grid;
                    auto const axis = r.to - r.from;
                    float const t =
                        std::clamp(glm::dot(pos - r.from, axis) / glm::dot(axis, axis), 0.F, 1.F);
                    if (glm::distance(pos, r.from + t * axis) > r.radius)
                        continue;
                    int const y = int(std::ceil(Terrain::relief(land, pos) / grid));
                    // Fast reaches start with a shallow sheet. A summit pool or
                    // flat reach can retain water almost to the lip.
                    float const level = r.elevation(t) - (r.elevations.x > r.elevations.y
                                                              ? r.depth - 0.34F
                                                              : (0.18F + 0.12F * t) * r.depth);
                    float const depth = level - y * grid;
                    if (depth > 0) {
                        auto &column = pending_[{x, y, z}];
                        column.depth = std::max(column.depth, double(depth));
                    }
                }
        }
    }
    else {
        for (auto const &c : saved.columns) {
            glm::vec2 const p = glm::vec2(c.x, c.z) * grid;
            if (!std::isfinite(c.discharge_x) || !std::isfinite(c.discharge_z) ||
                !std::isfinite(c.depth) || c.depth <= 0 || glm::any(glm::lessThan(p, bounds.min)) ||
                glm::any(glm::greaterThanEqual(p, bounds.max)) ||
                c.y == std::numeric_limits<int>::min() || c.y == sky ||
                terrain.sample(land, {c.x, c.y, c.z}).density < 0 ||
                terrain.sample(land, {c.x, c.y - 1, c.z}).density >= 0 ||
                !pending_
                     .emplace(glm::ivec3(c.x, c.y, c.z),
                              Column{c.depth, {c.discharge_x, c.discharge_z}})
                     .second)
                throw Error("invalid water column");
        }
    }
    reshape(land, terrain);
    generated_ = fresh && terrain.empty();
}

void Hydrology::reshape(Continent const &land, Terrain const &terrain, Terrain const &previous)
{
    generated_ = false;
    std::unordered_set<glm::ivec2> changed;
    for (auto brick : terrain.changed_bricks(previous))
        for (int x = brick.x; x < brick.x + Terrain::brick_cells; ++x)
            for (int z = brick.z; z < brick.z + Terrain::brick_cells; ++z) {
                changed.emplace(x, z);
                auto &top = edited_top_[{x, z}];
                top = std::max(top, brick.y + Terrain::brick_cells);
            }
    // A fill or a second scoop can close the inlet on an adjacent dry column.
    if (!reaches_.empty()) {
        auto const edited = std::vector(changed.begin(), changed.end());
        for (auto p : edited)
            for (auto d : sides)
                changed.emplace(p.x + d.x, p.y + d.z);
    }
    auto affected = [&](glm::ivec3 p) { return changed.contains({p.x, p.z}); };
    std::erase_if(spans_, [&](auto const &entry) { return affected(entry.first); });
    std::erase_if(intakes_, [&](auto const &inlet) { return affected(inlet.floor); });
    // Editing a single bank must not scan the catchments of the whole continent.
    std::unordered_set<int> cleared;
    bool embankments_changed = false;
    auto collect_rain = [&](glm::ivec2 p) {
        glm::vec2 const pos = glm::vec2(p) * grid;
        auto const b = land.bounds();
        if (glm::any(glm::lessThan(pos, b.min)) || glm::any(glm::greaterThanEqual(pos, b.max)))
            return;
        auto const index = glm::ivec2((pos - b.min) / basin_side);
        int const basin = index.y * width_ + index.x;
        auto &cells = basins_[basin].rain_cells;
        if (cleared.insert(basin).second)
            std::erase_if(cells, affected);
        float const bed = Terrain::relief(land, pos);
        int const base = int(std::ceil(bed / grid));
        int const start = std::max(base, edited_top_.contains(p) ? edited_top_.at(p) : base);
        int y = start;
        while (terrain.sample(land, {p.x, y - 1, p.y}).density >= 0)
            --y;
        if (y > base && !reaches_.empty() && land.geography(pos).y > 0) {
            raised_[p] = y * grid;
            embankments_changed = true;
        }
        else if (raised_.erase(p))
            embankments_changed = true;
        if (y >= base)
            return;
        cells.push_back({p.x, y, p.y});
        if (reaches_.empty())
            return;
        if (land.geography(pos).y > 0) {
            intakes_.push_back({cells.back(), WaterStencil{land, pos}, bed, false});
            return;
        }
        // The last dry column can open directly onto the side of the river.
        // Only unmodified, sky-connected riverbeds supply the cut. A second
        // cut on that side will instead participate in the fine solver.
        for (auto d : sides) {
            auto const neighbor = p + glm::ivec2{d.x, d.z};
            auto const point = glm::vec2(neighbor) * grid;
            auto const sample = land.geography(point);
            if (sample.y <= 0)
                continue;
            int const bottom = int(std::ceil(sample.x / grid));
            if (interval(land, terrain, {neighbor.x, bottom, neighbor.y}).regional)
                intakes_.push_back({cells.back(), WaterStencil{land, point}, sample.x, true});
        }
    };
    for (auto p : changed)
        collect_rain(p);
    if (!changed.empty())
        std::ranges::sort(intakes_, before, &Intake::floor);
    if (embankments_changed) {
        // Project fills onto the two crossing channel sections. Each lane
        // retains its highest sill, so a notch reopens only its own width.
        std::unordered_map<glm::ivec2, std::vector<float>> sections;
        int const width = std::max(1, int(std::round(reach_size_ / grid)));
        for (auto [p, height] : raised_) {
            auto const t = (glm::vec2(p) * grid - land.bounds().min) / land.tile_size();
            for (int axis = 0; axis < 2; ++axis) {
                auto const cross = 1 - axis;
                glm::ivec2 key;
                key[axis] = 2 * int(std::floor(t[axis])) + 1;
                key[cross] = 2 * int(std::floor(t[cross] + .5F));
                auto &lanes = sections[key];
                if (lanes.empty())
                    lanes.resize(width, -std::numeric_limits<float>::infinity());
                int const lane = std::min(width - 1, int(glm::fract(t[cross] + .5F) * width));
                lanes[lane] = std::max(lanes[lane], height);
            }
        }
        for (auto &face : faces_) {
            auto const key = 2 * land.water_tiles()[face.from] + glm::ivec2(face.direction);
            auto it = sections.find(key);
            if (it == sections.end())
                face.crests.clear();
            else
                face.crests = std::move(it->second);
        }
    }
    std::erase_if(rapids_, [&](glm::vec3 p) {
        return changed.contains(glm::ivec2(glm::round(glm::vec2(p.x, p.z) / grid)));
    });
    std::erase_if(flowing_, [&](glm::vec3 p) {
        return changed.contains(glm::ivec2(glm::round(glm::vec2(p.x, p.z) / grid)));
    });

    if (surface_) {
        for (auto &cell : cells_)
            std::fill_n(cell.blocked, 4, 0);
        std::erase_if(cells_, [&](Cell const &c) {
            if (!affected(c.p))
                return false;
            pending_.emplace(c.p, c.column);
            return true;
        });
        if (pending_.empty())
            return;
    }
    std::vector<std::pair<glm::ivec3, Column>> displaced;
    for (auto const &[p, column] : pending_) {
        if (column.depth >= .005F)
            damp_[{p.x, p.y + int(std::round(column.depth / grid)), p.z}] = 1;
        displaced.emplace_back(p, column);
    }
    pending_.clear();
    for (auto [p, column] : displaced) {
        int const bottom = p.y;
        // Backfill displaces water upwards. An opened floor drains into the
        // newly connected lower space. Closed cavities retain their own head.
        while (terrain.sample(land, p).density < 0)
            ++p.y;
        auto const span = interval(land, terrain, p);
        p.y = span.bottom;
        auto &target = pending_[p];
        target.depth += column.depth;
        if (p.y == bottom)
            target.transport = column.transport;
    }
    merge_pending(land, terrain);
    publish();
}

Hydrology::Column *Hydrology::find_column(glm::ivec3 p)
{
    auto it = std::lower_bound(cells_.begin(), cells_.end(), p,
                               [](Cell const &c, glm::ivec3 key) { return before(c.p, key); });
    if (it != cells_.end() && it->p == p)
        return &it->column;
    auto added = pending_.find(p);
    return added == pending_.end() ? nullptr : &added->second;
}

void Hydrology::merge_pending(Continent const &land, Terrain const &terrain)
{
    if (pending_.empty())
        return;
    auto const count = cells_.size();
    for (auto const &[p, column] : pending_)
        if (column.depth > 0)
            cells_.push_back({p, interval(land, terrain, p).ceiling, column});
    pending_.clear();
    auto middle = cells_.begin() + count;
    auto less = [](Cell const &a, Cell const &b) { return before(a.p, b.p); };
    std::sort(middle, cells_.end(), less);
    std::inplace_merge(cells_.begin(), middle, cells_.end(), less);
}

void Hydrology::update_climate()
{
    // The atmosphere exchanges water once per world second. Restoring a
    // fractional second must reproduce the last completed climate sample.
    double const time = std::floor(weather_seconds_);
    double const rain_age = std::fmod(time, weather_.cycle_seconds) - weather_.rain_start;
    raining_ = rain_age >= 0 && rain_age < weather_.rain_duration;
    double const hours = time / clock_.seconds_per_hour;
    double const phase = (clock_.initial_hour + hours - 15.) * std::numbers::pi / 12.;
    sea_temperature_ = weather_.temperature + weather_.daily_amplitude * std::cos(phase);
    // A raised cosine joins dry conditions with zero slope at both ends.
    double const intensity =
        raining_ && weather_.rain_per_second > 0
            ? .5 - .5 * std::cos(2. * std::numbers::pi * rain_age / weather_.rain_duration)
            : 0.;
    evaporation_factor_ = weather_.wind_speed * (1. - weather_.relative_humidity) *
                          std::lerp(1., weather_.rain_evaporation_scale, intensity);
}

void Hydrology::weather()
{
    // Exchange surface water on the same clock as catchment evaporation,
    // including when transport is paused or runs many sweeps per second.
    for (auto &c : cells_) {
        if (c.ceiling != sky)
            continue;
        auto &depth = c.column.depth;
        double const before = depth;
        double const temperature = sea_temperature_ - weather_.lapse_rate * (c.p.y * grid + depth);
        depth = std::max(0., depth - weather_.surface_evaporation * evaporation_factor_ *
                                         saturation_ratio(temperature));
        vapor_ += (before - depth) * area;
        if (before >= .005F && depth < .005F)
            damp_[{c.p.x, c.p.y + int(std::round(before / grid)), c.p.z}] = 1;
    }
    std::erase_if(cells_, [](Cell const &cell) { return cell.column.depth <= 0; });
    auto const count = basins_.size();
    double const rain =
        raining_ ? std::min(vapor_ / count, weather_.rain_per_second * tile_area) : 0;
    vapor_ = std::max(0., vapor_ - rain * count);
    std::vector<double> incoming(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto &volume = runoff_[i];
        auto const &b = basins_[i];
        auto &reserve = reserves_[i];
        double const temperature = sea_temperature_ - weather_.lapse_rate * b.elevation;
        double liquid = rain;
        if (b.outlet != -2) {
            if (temperature <= 0) {
                reserve.snow += rain;
                liquid = 0;
            }
            else if (reserve.snow > 0) {
                double const melt =
                    std::min(reserve.snow, temperature * weather_.melt_mm_per_degree_day * .001 *
                                               tile_area / seconds_per_day);
                reserve.snow -= melt;
                liquid += melt;
            }
        }
        // Only water falling or melting on the open footprint enters a pit.
        double const direct = liquid * area / tile_area;
        if (direct > 0)
            for (auto p : b.rain_cells) {
                auto *column = find_column(p);
                (column ? *column : pending_[p]).depth += direct / area;
            }
        volume += liquid - direct * b.rain_cells.size();
        if (b.lowest_vent != sky) {
            double const recharge = std::min(volume, weather_.infiltration * tile_area);
            volume -= recharge;
            reserve.groundwater += recharge;
        }
        if (volume <= 0)
            continue;
        double const evaporation_area = tile_area * (1 + b.upstream_tiles);
        auto const rate = b.outlet == -2 ? weather_.ocean_evaporation : weather_.land_evaporation;
        double const evaporated = std::min(volume, rate * evaporation_area * evaporation_factor_ *
                                                       saturation_ratio(temperature));
        volume -= evaporated;
        vapor_ += evaporated;
        if (b.outlet >= 0 && !b.water_tiles) {
            double const out = volume * settings_.runoff_fraction;
            incoming[b.outlet] += out;
            volume -= out;
        }
    }
    // Catchments intersecting the regional network discharge into that
    // network instead of also passing the same volume to a lower basin.
    double const surface_area = reach_size_ * reach_size_;
    for (auto &r : reaches_) {
        auto const &b = basins_[r.basin];
        double const inflow =
            runoff_[r.basin] * settings_.runoff_fraction / (b.water_tiles * surface_area);
        r.depth += inflow;
        double const temperature = sea_temperature_ - weather_.lapse_rate * (r.bed + r.depth);
        double const evaporation =
            std::min(r.depth, weather_.surface_evaporation * evaporation_factor_ *
                                  saturation_ratio(temperature));
        r.depth -= evaporation;
        vapor_ += evaporation * surface_area;
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (basins_[i].water_tiles)
            runoff_[i] *= 1 - settings_.runoff_fraction;
        runoff_[i] += incoming[i];
    }
}

std::vector<int> Hydrology::advance_interior(double step_seconds)
{
    auto const count = cells_.size();
    auto *cells = cells_.data();
    // Restrict only fully submerged 2 m squares. A sill, exposed bank or
    // spring retains the fine stencil. Floor division also aligns negative X/Z.
    constexpr int shift = 3;
    constexpr int width = 1 << shift;
    constexpr int samples = width * width;
    constexpr double dx = width * grid;

    struct Block {
        swe::Cell state{};
        double bed{}, highest = -std::numeric_limits<double>::infinity();
        double lowest_surface = std::numeric_limits<double>::infinity();
        int size{};
        bool fine{}, interior{};
        int adjacent[4]{-1, -1, -1, -1};
        double initial{}, minimum = std::numeric_limits<double>::infinity();
    };

    auto key = [](glm::ivec3 p) { return glm::ivec2{p.x >> shift, p.z >> shift}; };
    std::unordered_map<glm::ivec2, int> ids;
    std::vector<Block> blocks;
    if (count < 2 * samples)
        return {};
    std::vector<int> membership(count);
    blocks.reserve(count / samples);
    int id = -1;
    glm::ivec2 last{};
    for (std::size_t i = 0; i < count; ++i) {
        auto const &c = cells[i];
        auto k = key(c.p);
        if (id < 0 || k != last) {
            auto [it, added] = ids.try_emplace(k, int(blocks.size()));
            if (added)
                blocks.emplace_back();
            id = it->second;
            last = k;
        }
        auto &b = blocks[id];
        membership[i] = id;
        auto const h = c.column.depth;
        if (c.ceiling != sky || h < .005)
            b.fine = true;
        double const bed = c.p.y * grid;
        b.bed += bed;
        b.highest = std::max(b.highest, bed);
        b.lowest_surface = std::min(b.lowest_surface, bed + h);
        b.minimum = std::min(b.minimum, h);
        b.state.h += h;
        b.state.u += c.column.transport.x;
        b.state.v += c.column.transport.y;
        ++b.size;
    }
    for (auto const &spring : springs_)
        for (auto p : spring.outlets)
            if (auto it = ids.find(key(p)); it != ids.end())
                blocks[it->second].fine = true;
    for (auto &b : blocks)
        b.fine |= b.size != samples || b.lowest_surface <= b.highest;
    // Keep two full tiles of fine samples around shorelines and vents.
    for (auto const &[k, index] : ids) {
        auto &b = blocks[index];
        b.interior = !b.fine && std::ranges::all_of(sides, [&](auto d) {
            auto it = ids.find(k + glm::ivec2{d.x, d.z});
            auto outer = ids.find(k + 2 * glm::ivec2{d.x, d.z});
            return it != ids.end() && !blocks[it->second].fine && outer != ids.end() &&
                   !blocks[outer->second].fine;
        });
    }
    std::vector<int> active;
    for (auto const &[k, index] : ids) {
        auto &b = blocks[index];
        if (!b.interior)
            continue;
        for (int j = 0; j < 4; ++j) {
            auto it = ids.find(k + glm::ivec2{sides[j].x, sides[j].z});
            if (it != ids.end() && blocks[it->second].interior)
                b.adjacent[j] = it->second;
        }
        if (std::ranges::max(b.adjacent) < 0)
            continue;
        active.push_back(index);
        b.bed /= samples;
        auto &a = b.state;
        a.u /= a.h;
        a.v /= a.h;
        a.h /= samples;
        b.initial = a.h;
    }
    // The fine pass owns every mixed face. Zero exchange here leaves
    // those transfers to its single donor and receiver, including caves.
    double const g = settings_.gravity;
    std::vector<swe::Cell> next(active.size());
    for (double left = step_seconds; left > 0 && !active.empty();) {
        double speed = 0;
        for (int index : active) {
            auto &a = blocks[index].state;
            a.c = std::sqrt(g * a.h);
            speed = std::max(speed, a.c + std::max(std::abs(a.u), std::abs(a.v)));
        }
        double const dt = std::min(left, .4 * dx / speed);
        left -= dt;
        for (std::size_t n = 0; n < active.size(); ++n) {
            auto const &b = blocks[active[n]];
            auto const a = b.state;
            double h = a.h, x = h * a.u, z = h * a.v;
            for (int j = 0; j < 4; ++j) {
                if (b.adjacent[j] < 0)
                    continue;
                auto const &other = blocks[b.adjacent[j]];
                auto f = swe::face(a, other.state, b.bed - other.bed, g, sides[j].x, sides[j].z);
                h -= dt / dx * f.mass;
                x -= dt / dx * f.x;
                z -= dt / dx * f.z;
            }
            double const inv = h > 1e-5 ? 1 / h : 0;
            next[n] = {h, x * inv, z * inv, 0};
        }
        for (std::size_t n = 0; n < active.size(); ++n)
            blocks[active[n]].state = next[n];
    }
    for (std::size_t i = 0; i < count; ++i) {
        auto &block = membership[i];
        auto const &b = blocks[block];
        if (b.initial == 0) {
            block = -1;
            continue;
        }
        auto &c = cells[i].column;
        double const change = b.state.h - b.initial;
        // Shift the free surface uniformly unless a shallow sample
        // would drain. In that case remove the same volume fraction.
        c.depth = change > -b.minimum ? c.depth + change : c.depth * (b.state.h / b.initial);
        c.transport = {c.depth * b.state.u, c.depth * b.state.v};
    }
    return membership;
}

// Match WaterSurface and the render pages, retaining full simulation precision.
double Hydrology::regional_depth(WaterStencil const &stencil) const
{
    double depth = 0;
    for (int i = 0; i < 4; ++i)
        if (int index = stencil.indices[i]; index >= 0)
            depth += stencil.weights[i] * reaches_[index].depth;
    return depth;
}

void Hydrology::return_water(WaterStencil const &stencil, double volume)
{
    // Dry land corners contribute no storage, even when the water is
    // interpolated almost all the way down to zero on the shore.
    double weight = 0;
    for (int i = 0; i < 4; ++i)
        if (stencil.indices[i] >= 0)
            weight += stencil.weights[i];
    double const depth = volume / (weight * reach_size_ * reach_size_);
    for (int i = 0; i < 4; ++i)
        if (int index = stencil.indices[i]; index >= 0)
            reaches_[index].depth += depth * stencil.weights[i];
}

void Hydrology::regional_flow(double seconds)
{
    double const surface_area = reach_size_ * reach_size_;
    double const travel = seconds / reach_size_;
    double const conductance = settings_.flow_rate * travel;
    double const fraction = std::min(.25 * settings_.max_transfer_fraction, max_speed * travel);
    // One simultaneous, signed flux per face. Never spend incoming volume
    // in this step. A cell can export through at most four faces.
    for (auto &r : reaches_) {
        r.velocity = {};
        r.change = 0;
    }
    for (auto const &face : faces_) {
        auto &a = reaches_[face.from];
        auto *b = face.to < 0 ? nullptr : &reaches_[face.to];
        double const left = a.bed + a.depth;
        double const right = b ? b->bed + b->depth : 0.;
        if (!b && left <= 0)
            continue;
        bool const forward = left >= right;
        auto const &source = forward ? a : *b;
        double const high = std::max(left, right);
        double const low = std::min(left, right);
        // Limit the flux by both the head difference and mobile depth.
        // A perched reach can drain over a drop even when beds do not overlap.
        auto transfer = [&](double sill) {
            double const opening = std::max(0., high - sill);
            double const mobile = std::min(source.depth, opening);
            // Bed drag dominates in shallow reaches. Below one metre use
            // thin-film mobility (speed proportional to depth squared).
            // The last film can still flow, evaporate or drain into a cut.
            constexpr double drag_depth = 1.;
            double const relative = std::min(1., mobile / drag_depth);
            return std::min(mobile * fraction * relative * relative,
                            std::min(high - low, opening) * conductance);
        };
        double depth = 0;
        if (face.crests.empty())
            depth = transfer(b ? source.bed : std::max(source.bed, 0.));
        else {
            for (double crest : face.crests)
                depth += transfer(b ? crest : std::max(crest, 0.));
            depth /= face.crests.size();
        }
        if (depth <= 0)
            continue;
        if (!forward)
            depth = -depth;
        a.change -= depth;
        auto const flux = face.direction * float(.5 * depth / travel);
        a.velocity += flux;
        if (b) {
            b->change += depth;
            b->velocity += flux;
        }
        else
            runoff_[~face.to] += depth * surface_area;
    }
    for (auto &r : reaches_) {
        r.depth = std::max(0., r.depth + r.change);
        r.velocity /= std::max(.01F, float(r.depth));
        float const speed2 = glm::dot(r.velocity, r.velocity);
        if (speed2 > max_speed * max_speed)
            r.velocity *= max_speed / std::sqrt(speed2);
    }
    // A cut reaching the open channel exchanges volume in both directions.
    // Above the original bed, unedited water remains on the coarse grid.
    double const pressure = std::min(.25, settings_.flow_rate * seconds);
    for (auto const &[floor, source, bed, lateral] : intakes_) {
        auto *column = find_column(floor);
        double const bottom = floor.y * grid;
        double const local = bottom + (column ? column->depth : 0.);
        double const depth = regional_depth(source);
        double const sill = std::max(double(bed), bottom);
        double const difference = std::max(bed + depth, sill) - std::max(local, sill);
        if (difference > 0) {
            // Debit each wet corner in proportion to its contribution to
            // this depth. An empty corner cannot supply a neighbouring cut.
            double const volume = std::min(difference * pressure * area,
                                           depth * surface_area * settings_.max_transfer_fraction);
            double const fraction = volume / (depth * surface_area);
            for (int i = 0; i < 4; ++i)
                if (int index = source.indices[i]; index >= 0) {
                    auto &stored = reaches_[index].depth;
                    stored -= stored * source.weights[i] * fraction;
                }
            (column ? *column : pending_[floor]).depth += volume / area;
        }
        // Horizontal outflow is already handled by the shared face in flow().
        else if (!lateral && difference < 0 && column) {
            double const amount =
                std::min(-difference * pressure, column->depth * settings_.max_transfer_fraction);
            column->depth -= amount;
            return_water(source, amount * area);
        }
    }
}

void Hydrology::flow(Continent const &land, Terrain const &terrain, double step_seconds)
{
    if (!reaches_.empty())
        regional_flow(step_seconds);
    flowing_.clear();
    rapids_.clear();
    impacts_.clear();
    auto const drying = float(step_seconds / settings_.bank_drying_seconds);
    std::erase_if(damp_, [drying](auto const &entry) { return entry.second <= drying; });
    for (auto &[key, wet] : damp_)
        wet -= drying;
    // Only a changing waterline leaves a new mark. Remember the height before
    // springs and transfers without inserting every wet column into damp_.
    for (auto &[p, ceiling, column, blocked] : cells_) {
        column.previous_top =
            column.depth >= .005F ? p.y + int(std::round(column.depth / grid)) : sky;
    }
    // Unconfined storage: dV = specific yield * catchment area * dH.
    double const storage = weather_.specific_yield * tile_area;
    for (auto const &[vent, basin, rate, outlets] : springs_) {
        auto &water = reserves_[basin].groundwater;
        if (water <= 0 || interval(land, terrain, vent).ceiling != sky)
            continue; // A buried vent cannot migrate onto the dam.
        double const datum = basins_[basin].lowest_vent * grid;
        double const capacity = double(rate) / outlets.size();
        double const before = water;
        float surface = vent.y * grid;
        for (auto p : outlets) {
            auto const span = interval(land, terrain, p);
            if (span.ceiling != sky)
                continue;
            glm::ivec3 const key{p.x, span.bottom, p.z};
            auto *found = find_column(key);
            double const head = span.bottom * grid + (found ? found->depth : 0.);
            if (p == vent)
                surface = float(head);
            double const difference = datum + water / storage - head;
            if (difference <= 0)
                continue;
            // Linear conductance up to the rated flow at 1 m of head.
            // Integrate the pressure difference as the aquifer drains and
            // the receiving water rises. No bank elevation enters this law.
            constexpr double rated_head = 1.;
            double const inverse_area = 1. / storage + 1. / area;
            double const full = std::min(capacity * step_seconds,
                                         std::max(0., difference - rated_head) / inverse_area);
            double const remaining = capacity * step_seconds - full;
            double const release = full + std::min(difference, rated_head) *
                                              -std::expm1(-remaining * inverse_area / rated_head) /
                                              inverse_area;
            double const volume = std::min(water, release);
            if (volume <= 0)
                continue;
            water -= volume;
            (found ? *found : pending_[key]).depth += volume / area;
        }
        if (water < before)
            flowing_.push_back({vent.x * grid, surface, vent.z * grid});
    }

    merge_pending(land, terrain);
    // No insertion into cells_ until all four faces have been processed.
    auto *cells = cells_.data();
    auto const count = cells_.size();

    // Exact damping of existing momentum and its time average for mass flux.
    float const decay = float(std::exp(-step_seconds / settings_.inertia_decay_seconds));
    float const mean_decay = float(-std::expm1(-step_seconds / settings_.inertia_decay_seconds) *
                                   settings_.inertia_decay_seconds / step_seconds);

    struct Neighbors {
        Cell *side[4]{};
        glm::vec2 previous{};
        double depth{};
    };

    std::vector<Neighbors> links(count);
    auto *neighbors = links.data();
    std::vector<int> membership;
    if (settings_.mixed_swe && settings_.flow_rate > 0)
        membership = advance_interior(step_seconds);
    // Link open columns with two linear scans. Below a higher neighbor's
    // floor we still search for a cave before reaching the open interval.
    std::size_t cursor[2]{};
    for (std::size_t i = 0; i < count; ++i) {
        auto &c = cells[i];
        // Read both sides at the same time. Incoming water cannot cross a
        // second face in this sweep just because its destination sorts later.
        neighbors[i].depth = c.column.depth;
        neighbors[i].previous = c.column.transport;
        c.column.transport.x *= c.ceiling == sky ? decay : 0.F;
        c.column.transport.y *= c.ceiling == sky ? decay : 0.F;
        if (c.ceiling != sky)
            continue;
        for (std::size_t axis = 0; axis < 2; ++axis) {
            int const x = c.p.x + (axis == 0);
            int const z = c.p.z + (axis == 1);
            auto &j = cursor[axis];
            while (j < count && (cells[j].ceiling != sky || cells[j].p.x < x ||
                                 (cells[j].p.x == x && cells[j].p.z < z)))
                ++j;
            if (j == count || cells[j].p.x != x || cells[j].p.z != z)
                continue;
            neighbors[i].side[2 * axis] = &cells[j];
            neighbors[j].side[2 * axis + 1] = &c;
        }
    }
    // Linearized shallow water with a game-scale wave speed c. The diffusive
    // part of the face flux is c * (hL - hR) / 2. Bound its 2D Courant number.
    float const pressure = std::min(0.25F, float(settings_.flow_rate * step_seconds));
    float const carry = float(0.5 * step_seconds / grid) * mean_decay;
    float const wave_speed = float(2 * grid * pressure / step_seconds);
    float const impulse = carry * wave_speed * wave_speed;
    for (std::size_t i = 0; i < count; ++i) {
        auto const index = step_ % 2 ? count - 1 - i : i;
        auto &here = cells[index];
        auto const p = here.p;
        double &h = here.column.depth;
        auto const &from = neighbors[index];
        double remaining = from.depth;
        for (std::size_t side = 0; side < std::size(sides); ++side) {
            auto const d = sides[side];
            auto *open = neighbors[index].side[side];
            if (!membership.empty() && membership[index] >= 0 && open &&
                membership[open - cells] >= 0)
                continue;
            auto &blocked = here.blocked[side];
            if (blocked * grid >= from.depth)
                continue;
            glm::ivec3 q{p.x + d.x, p.y + blocked, p.z + d.z};
            // Search only the wetted part of the shared vertical face.
            while (q.y < here.ceiling && (q.y - p.y) * grid < from.depth) {
                auto const other =
                    open && open->p.y <= q.y ? Span{open->p.y, sky} : interval(land, terrain, q);
                if (other.bottom == other.ceiling) {
                    if (q.y == p.y + blocked)
                        ++blocked;
                    ++q.y;
                    continue;
                }
                double const available = remaining - (q.y - p.y) * grid;
                auto const target = glm::ivec3(q.x, other.bottom, q.z);
                constexpr float min_drop = 0.0001F;
                double const head = (p.y - target.y) * grid + from.depth;
                if (head <= min_drop) {
                    q.y = other.ceiling;
                    continue;
                }
                bool const surface = here.ceiling == sky && other.ceiling == sky;
                if (other.regional && !open) {
                    // Re-enter the reservoir instead of expanding a second
                    // quarter-metre flood across the entire lake.
                    auto const point = glm::vec2(q.x, q.z) * grid;
                    WaterStencil const stencil{land, point};
                    double const level = land.geography(point).x + regional_depth(stencil);
                    double const drop =
                        p.y * grid + from.depth - std::max(level, double(q.y * grid));
                    if (drop > min_drop && available > 0) {
                        double const amount =
                            std::min(available * settings_.max_transfer_fraction, drop * pressure);
                        return_water(stencil, amount * area);
                        remaining -= amount;
                        h -= amount;
                    }
                    q.y = other.ceiling;
                    continue;
                }
                // Dry neighbors may already have received water in pending_.
                // Their initial depth and discharge are still zero.
                auto const *to = surface && open ? &neighbors[open - cells] : nullptr;
                Column *destination =
                    surface ? (open ? &open->column : nullptr) : find_column(target);
                double const level =
                    surface ? (to ? to->depth : 0.F) : (destination ? destination->depth : 0.F);
                double const difference = head - level;
                double drive = difference * pressure;
                float force = 0;
                if (surface) {
                    float const normal =
                        d.x ? d.x * (from.previous.x + (to ? to->previous.x : 0.F))
                            : d.z * (from.previous.y + (to ? to->previous.y : 0.F));
                    drive += carry * normal;
                    // Integrate -c² grad(surface height) with the same drag.
                    // Limit the pressure column to the submerged face.
                    force = impulse * std::clamp(difference, -from.depth, from.depth);
                    here.column.transport.x += d.x * force;
                    here.column.transport.y += d.z * force;
                }
                if (drive > min_drop * pressure && available > 0) {
                    double const amount =
                        std::min(available * settings_.max_transfer_fraction, drive);
                    // Only actual downhill transfers throw up spray. Subsample in
                    // world space so a stationary cascade has stable emitters.
                    if (difference > 0.12F && amount > 0.012F && (p.x + 3 * p.z) % 5 == 0)
                        rapids_.push_back(
                            {(p.x + 0.5F * d.x) * grid, p.y * grid + h, (p.z + 0.5F * d.z) * grid});
                    if (!destination)
                        destination = &pending_[target];
                    // Advect both components with the outgoing share of the
                    // donor's momentum, including motion tangent to this face.
                    // Divide first: amount / depth is bounded by one, but the
                    // reciprocal of a draining film's depth can overflow.
                    float const fraction =
                        here.ceiling == sky ? (amount / from.depth) * decay : 0.F;
                    float const x = from.previous.x * fraction, z = from.previous.y * fraction;
                    here.column.transport.x -= x;
                    here.column.transport.y -= z;
                    if (surface) {
                        // A newly wetted cell has no sweep of its own yet.
                        // Apply its half of the pressure gradient at this face.
                        if (!to) {
                            destination->transport.x += d.x * force;
                            destination->transport.y += d.z * force;
                        }
                        destination->transport.x += x;
                        destination->transport.y += z;
                    }
                    else {
                        // Confined water still uses head-driven exchange.
                        float const flux = amount * grid / float(2 * step_seconds);
                        if (here.ceiling != sky) {
                            here.column.transport.x += d.x * flux;
                            here.column.transport.y += d.z * flux;
                        }
                        if (other.ceiling != sky) {
                            destination->transport.x += d.x * flux;
                            destination->transport.y += d.z * flux;
                        }
                    }
                    remaining -= amount;
                    if (difference > .35F && amount > .015F && (p.x + 3 * p.z) % 5 == 0)
                        impacts_.push_back(
                            {target.x * grid, target.y * grid + level + amount, target.z * grid});
                    destination->depth += amount;
                    h -= amount;
                }
                q.y = other.ceiling;
            }
        }
    }
    // wet_bank interpolates within one cell of a mark and fades to zero
    // 0.48 m below it (shaders/modules/water_field.slang). Keep marks at
    // unknown edges and in caves. Check before erasing cells invalidates links.
    constexpr float wet_reach = .48F;
    for (std::size_t i = 0; i < count; ++i) {
        auto const &[p, ceiling, column, blocked] = cells[i];
        int const old = column.previous_top;
        if (old == sky ||
            (column.depth >= .005F && p.y + int(std::round(column.depth / grid)) >= old))
            continue;
        if (ceiling == sky && (old - p.y) * grid >= wet_reach) {
            auto const below = [old](Cell const *c) {
                return c && (old - c->p.y) * grid >= wet_reach;
            };
            auto const &side = neighbors[i].side;
            if (below(side[0]) && below(side[1]) && below(side[2]) && below(side[3])) {
                auto const &east = neighbors[side[0] - cells].side;
                auto const &west = neighbors[side[1] - cells].side;
                if (below(east[2]) && below(east[3]) && below(west[2]) && below(west[3]))
                    continue;
            }
        }
        damp_[{p.x, old, p.z}] = 1;
    }
    std::erase_if(cells_, [](Cell const &entry) { return entry.column.depth <= 0; });
    merge_pending(land, terrain);
    // Limit velocity at the wet/dry front, including newly wetted cells.
    for (auto &[p, ceiling, column, blocked] : cells_) {
        auto &q = column.transport;
        float const limit = column.depth * max_speed;
        float const norm2 = q.x * q.x + q.y * q.y;
        if (ceiling == sky && norm2 > limit * limit)
            q *= limit / std::sqrt(norm2);
    }
}

void Hydrology::publish()
{
    auto result = std::make_shared<WaterSurface>();
    // Sub-centimetre-per-second changes are imperceptible in the ripple
    // shader. Quantize only the published current, leaving storage untouched.
    result->regional.reserve(reaches_.size());
    for (auto const &r : reaches_)
        result->regional.push_back({std::int32_t(std::round(r.depth * 1000)),
                                    std::int16_t(std::round(r.velocity.x * 100)),
                                    std::int16_t(std::round(r.velocity.y * 100))});
    result->settings = settings_;
    result->raining = raining_;
    if (raining_)
        result->freezing_height = weather_.lapse_rate > 0
                                      ? float(sea_temperature_ / weather_.lapse_rate)
                                      : (sea_temperature_ > 0 ? float(sky) : -float(sky));
    result->springs = flowing_;
    result->rapids = rapids_;
    result->impacts = impacts_;
    result->columns.reserve(cells_.size());
    result->exposed.reserve(cells_.size());
    result->velocity.reserve(cells_.size());
    for (auto const &[p, ceiling, column, blocked] : cells_) {
        // A flooded interval can carry pressure above its roof. Only expose
        // the submerged part to the renderer; keep the full volume in the solver.
        double const depth =
            ceiling == sky ? column.depth : std::min(column.depth, double(ceiling - p.y) * grid);
        result->columns.push_back({p.x, p.y, p.z, depth, column.transport.x, column.transport.y});
        result->exposed.push_back(ceiling == sky);
        float const divisor = std::max(.01F, float(depth));
        float const x = column.transport.x / divisor, z = column.transport.y / divisor;
        float const speed_squared = x * x + z * z;
        float const scale =
            speed_squared > max_speed * max_speed ? std::sqrt(speed_squared) / max_speed : 1.F;
        result->velocity.emplace_back(x / scale, z / scale);
        damp_.erase({p.x, p.y + int(std::round(depth / grid)), p.z});
    }
    for (auto const &[key, wet] : damp_)
        result->damp.emplace_back(glm::vec3(key) * grid, wet);
    if (!surface_ || surface_->regional != result->regional ||
        surface_->freezing_height != result->freezing_height ||
        surface_->velocity != result->velocity || surface_->damp != result->damp ||
        surface_->impacts != result->impacts || surface_->exposed != result->exposed ||
        surface_->rapids != result->rapids || surface_->raining != result->raining ||
        surface_->springs != result->springs || surface_->columns != result->columns)
        surface_ = std::move(result);
}

void Hydrology::update(Continent const &land, Terrain const &terrain, float seconds)
{
    auto const rate = settings_.tick_rate;
    double const step_seconds = 1.0 / rate;
    constexpr double max_flow_step = 0.25;
    int const sweeps = int(std::ceil(step_seconds / max_flow_step));
    double const end = weather_seconds_ + seconds;
    bool changed = false;
    // Split long updates at weather boundaries so later rainfall cannot
    // feed earlier flow steps. Preserve partial ticks across boundaries.
    while (weather_seconds_ < end) {
        double const boundary = std::floor(weather_seconds_) + 1;
        double const next = std::min(boundary, end);
        double const pending =
            (remainder_ + (next - weather_seconds_) * settings_.time_scale) * rate;
        double const ticks = std::floor(pending);
        remainder_ = (pending - ticks) / rate;
        weather_seconds_ = next;
        for (double tick = 0; tick < ticks; ++tick) {
            auto const phase = step_++ % rate;
            elapsed_ns_ += (phase + 1) * second / rate - phase * second / rate;
            for (int i = 0; i < sweeps; ++i)
                flow(land, terrain, step_seconds / sweeps);
        }
        if (next == boundary) {
            update_climate();
            weather();
            merge_pending(land, terrain);
        }
        changed |= ticks > 0 || next == boundary;
    }
    if (changed)
        publish();
}

WaterState Hydrology::save() const
{
    WaterState state{elapsed_ns_,       step_,     remainder_,      vapor_, runoff_,
                     surface_->columns, reserves_, weather_seconds_};
    for (std::size_t i = 0; i < cells_.size(); ++i)
        state.columns[i].depth = cells_[i].column.depth;
    state.regional_depths.reserve(reaches_.size());
    for (auto const &r : reaches_)
        state.regional_depths.push_back(r.depth);
    return state;
}
} // namespace lc1
