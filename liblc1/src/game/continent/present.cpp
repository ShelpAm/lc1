#include "layout.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/image.hpp"
#include <array>
#include <fstream>
#include <rfl/yaml.hpp>
#include <utility>

namespace lc1 {
namespace {
using XZ = std::array<float, 2>;
using XYZ = std::array<float, 3>;

struct PlaceFile {
    std::uint32_t id;
    std::string name;
    LocationType type;
    XZ low, high, entrance;
};

struct RoadFile {
    std::uint32_t id;
    std::string name;
    std::uint32_t from, to;
    float width;
    std::vector<XZ> points;
};

struct RidgeFile {
    XZ start, end;
    float radius, peak, crest;
    rfl::DefaultVal<float> ruggedness{0.F};
    rfl::DefaultVal<float> erosion_scale{0.F};
};

struct TunnelFile {
    XYZ from, to;
    float radius;
};

struct RiverFile {
    XZ from, to;
    float radius, depth;
    float spring_flow;
    rfl::DefaultVal<std::array<float, 2>> elevations{};
    rfl::DefaultVal<float> spring_radius{0.F};
};

struct RoutineFile {
    std::string name;
    XZ home, work, exchange, rest;
    float start;
    DailyTask task;
};

struct ShopSignFile {
    XYZ base;
    ShopSign::Goods goods;
};

struct MapFile {
    std::string id;
    std::uint32_t version;
    XZ origin;
    float tile_size;
    XYZ spawn;
    std::vector<PlaceFile> locations;
    std::vector<RoutineFile> routines;
    std::vector<RoadFile> roads;
    std::vector<RidgeFile> ridges;
    std::vector<TunnelFile> tunnels;
    std::uint32_t seed;
    float minimum_support;
    std::vector<RiverFile> rivers;
    std::vector<XYZ> pilgrim_path;
    rfl::DefaultVal<std::map<std::string, ShopSignFile>> shop_signs{};
    rfl::DefaultVal<std::vector<DefenseLayout>> defenses{};
};

template <class T> T read_map(std::filesystem::path const &path)
{
    std::ifstream stream{path};
    if (!stream)
        throw Error("cannot open map {}", path.string());
    auto file = rfl::yaml::read<T, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!file)
        throw Error("cannot read map {}: {}", path.string(), file.error().what());
    return std::move(*file);
}
} // namespace

ContinentData read_layout(std::filesystem::path const &path,
                          std::vector<std::vector<TileData>> tiles)
{
    auto map = read_map<MapFile>(path);
    auto const rows = tiles.size(), columns = tiles.front().size();
    auto xz = [](XZ p) { return glm::vec2{p[0], p[1]}; };
    auto xyz = [](XYZ p) { return glm::vec3{p[0], p[1], p[2]}; };
    ContinentData data{
        .origin = xz(map.origin),
        .tile_size = map.tile_size,
        .tiles = std::move(tiles),
        .spawn = xyz(map.spawn),
        .patches = {},
        .blocks = {},
        .regions = {{RegionId{1}, "Imperial Lowlands", RegionType::Plain},
                    {RegionId{2}, "Woodlands", RegionType::Forest},
                    {RegionId{3}, "Mountain Ranges", RegionType::Highlands},
                    {RegionId{4}, "Western Wastes", RegionType::Wasteland},
                    {RegionId{6}, "Northern Tundra", RegionType::Tundra},
                    {RegionId{7}, "Boreal Forest", RegionType::Taiga},
                    {RegionId{8}, "Eastern Isles", RegionType::Archipelago},
                    {RegionId{5}, "Open Sea", RegionType::Sea}},
        .locations = {},
        .roads = {},
    };
    for (auto const &[name, sign] : map.shop_signs.value()) {
        auto const base = xyz(sign.base);
        data.shop_signs.emplace(name, ShopSign{base, sign.goods});
        // Both printed faces share one solid panel and two posts.
        data.blocks.push_back({base + glm::vec3{-.86F, ShopSign::bottom, -.08F},
                               base + glm::vec3{.86F, ShopSign::top, .08F},
                               ContinentSurface::Wood});
        for (float x : {-.75F, .75F})
            data.blocks.push_back({base + glm::vec3{x - .07F, 0, -.075F},
                                   base + glm::vec3{x + .07F, ShopSign::bottom, .075F},
                                   ContinentSurface::Wood});
    }
    for (auto const &r : map.routines) {
        if (!data.routines
                 .emplace(r.name, DailyRoutine{xz(r.home), xz(r.work), xz(r.exchange), xz(r.rest),
                                               r.start, r.task})
                 .second)
            throw Error("duplicate daily routine {}", r.name);
    }
    for (auto &p : map.locations) {
        auto const tile = glm::floor((xz(p.entrance) - data.origin) / data.tile_size);
        if (!(tile.x >= 0 && tile.y >= 0 && tile.x < columns && tile.y < rows))
            throw Error("invalid entrance for {}", p.name);
        auto const region =
            data.tiles[static_cast<unsigned>(tile.y)][static_cast<unsigned>(tile.x)].region;
        data.locations.push_back({LocationId{p.id},
                                  std::move(p.name),
                                  p.type,
                                  region,
                                  {xz(p.low), xz(p.high)},
                                  xz(p.entrance)});
    }
    data.defenses = std::move(map.defenses.value());
    for (auto const &site : data.defenses) {
        if (site.kind < BuildKind::Gate || site.turns > 3 || !std::isfinite(site.x) ||
            !std::isfinite(site.z) ||
            !std::ranges::contains(data.locations, LocationId{site.town}, &Location::id))
            throw Error("invalid military building for town {}", site.town);
    }
    for (auto &r : map.roads) {
        Road road{RoadId{r.id},     std::move(r.name), LocationId{r.from},
                  LocationId{r.to}, r.width,           {}};
        for (auto point : r.points)
            road.points.push_back(xz(point));
        data.roads.push_back(std::move(road));
    }
    for (auto const &r : map.ridges)
        data.hills.push_back({xz(r.start), r.radius, r.peak, xz(r.end), r.crest,
                              r.ruggedness.value(), r.erosion_scale.value()});
    for (auto const &t : map.tunnels)
        data.tunnels.push_back({xyz(t.from), xyz(t.to), t.radius});
    for (auto p : map.pilgrim_path)
        data.pilgrim_path.push_back(xyz(p));
    data.seed = map.seed;
    data.minimum_support = map.minimum_support;
    for (auto const &r : map.rivers)
        data.rivers.push_back({xz(r.from), xz(r.to), r.radius, r.depth, r.spring_flow,
                               xz(r.elevations.value()), r.spring_radius.value()});
    data.identity = {map.id, map.version};
    return data;
}

Continent Continent::make_present(std::filesystem::path const &server_root,
                                  std::span<ContinentBlock const> spawn_blocks)
{
    auto const atlas = Image::load_from_file(server_root / "maps/present-terrain.png");
    auto const columns = atlas.extent.x, rows = atlas.extent.y;
    std::vector tiles(rows, std::vector(columns, TileData{}));
    // R = region, GB = level in decimetres, A = inverse water depth in 5 cm steps.
    auto pixels = atlas.bytes();
    for (auto &row : tiles)
        for (auto &tile : row) {
            auto const depth = (255 - pixels[3]) * .05F;
            tile = {RegionId{pixels[0]}, (pixels[1] * 256 + pixels[2]) * .1F - depth, depth};
            pixels = pixels.subspan(4);
        }
    auto data = read_layout(server_root / "maps/present.yaml", std::move(tiles));
    if (data.identity != ContinentIdentity{"present", present_continent_version})
        throw Error("expected present map version {}", present_continent_version);
    add_starter_buildings(data);
    add_regional_settlements(data);
    return Continent{std::move(data), spawn_blocks};
}
} // namespace lc1
