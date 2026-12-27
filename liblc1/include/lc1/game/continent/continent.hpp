#pragma once

#include "lc1/game/continent/identity.hpp"
#include "lc1/game/world/construction.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lc1 {

enum class RegionType : std::uint8_t {
    Plain,
    Forest,
    Mountain,
    Wasteland,
    Highlands,
    Tundra,
    Taiga,
    Archipelago,
    Sea,
};

// Stable identities, independent of vector order. Zero is reserved for an invalid ID.
enum class RegionId : std::uint32_t {};
enum class LocationId : std::uint32_t {};
enum class RoadId : std::uint32_t {};

struct Region {
    RegionId id;
    std::string name;
    RegionType type = RegionType::Plain;

    bool walkable() const;
};

struct TileData {
    RegionId region{1};
    float elevation = 0; // Dry ground or riverbed at the NW corner, in metres.
    float water_depth = 0;
};

enum class ContinentSurface { Grass, Road, Stone, Plaster, Roof, Wood, Window, Foliage, Canvas };

// XZ coordinates, in metres. Geometry, movement and city placement share these bounds.
struct GroundBounds {
    glm::vec2 min;
    glm::vec2 max;
};

struct ShopSign {
    static constexpr float bottom = .4F, top = 2.34F;

    enum class Goods { Grain, Equipment };
    glm::vec3 base;
    Goods goods;
};

struct CityWall {
    LocationId town;
    GroundBounds bounds;
    unsigned turns = 0;
};

struct GroundPatch {
    GroundBounds bounds;
    ContinentSurface surface = ContinentSurface::Grass;
};

enum class BlockShape : std::uint8_t {
    Box,
    GableX,
    GableZ,
    CylinderX,
    CylinderY,
    CylinderZ,
    // A single model at the trunk replaces the two collision boxes of a standing tree.
    TreeTrunk,
    TreeCrown
};

// Static scenery can share a model across several collision blocks without a foundation.
enum class BlockModel : std::uint8_t { None, GateArch, Part };

struct ContinentBlock {
    glm::vec3 min;
    glm::vec3 max;
    ContinentSurface surface = ContinentSurface::Stone;
    bool solid = true;
    // Solid boxes always support feet. Set this for a non-solid platform.
    bool walkable_top = false;
    // Shape axes are explicit; bounds remain the conservative collision volume.
    BlockShape shape = BlockShape::Box;
    std::uint32_t building = 0;
    BlockModel model = BlockModel::None;
};

// A point on a terrain or walkable surface. `normal` is the surface normal used for
// slope checks and rendering; `height` is the world-space Y of the surface.
struct GroundSample {
    float height = 0.0F;
    glm::vec3 normal{0.0F, 1.0F, 0.0F};
};

enum class LocationType : std::uint8_t {
    City,
    Town,
    Village,
    Fortress,
    Port,
    Ruins,
    Camp,
    Farm,
    Pasture,
    Mill,
    Station,
    Watchtower,
    Quarry,
    Fishery,
    Wilderness
};

// Spatial layout only. A location may span tiles/regions; region identifies its entrance.
// Ownership, resources and garrison belong to persistent game state, keyed by id.
struct Location {
    LocationId id;
    std::string name;
    LocationType type;
    RegionId region;
    GroundBounds bounds;
    glm::vec2 entrance;
};

// Undirected connection between location entrances. Points are an XZ centreline in metres.
// Roads paint the existing ground; they do not override terrain or building collision.
struct Road {
    RoadId id;
    std::string name;
    LocationId from;
    LocationId to;
    float width;
    std::vector<glm::vec2> points;

    float length() const;
    bool contains(glm::vec2 position, float clearance = 0.0F) const;
};

struct LandmarkLabel {
    std::string text_id;
    glm::vec3 position;
    float line_height;
    std::uint32_t building = 0;
    float reading_distance = 0; // Zero keeps location labels visible at all distances.
};

struct River {
    glm::vec2 from, to;
    float radius;
    float depth;
    float spring_flow = 0;   // m³/s at the upstream endpoint. Zero for ordinary reaches.
    glm::vec2 elevations{0}; // Bank elevations along the centreline, upstream to downstream.
    float spring_radius = 0; // m. A zero radius denotes a single outlet cell.

    float valley_radius() const { return radius + std::min(elevations.x * .28F, 26.F); }

    float elevation(float t) const { return glm::mix(elevations.x, elevations.y, t); }
};

struct BuildingAppearance {
    std::string model;
    float eaves = 0;       // Absolute wall top in metres.
    float rise = 0;        // Ridge above the eaves.
    int quarter_turns = 0; // Front faces +Z before rotation about Y.
};

struct Foundation {
    GroundBounds bounds;
    float bottom;
    BuildingAppearance appearance{};
};

struct TerrainTunnel {
    glm::vec3 from, to;
    float radius;
};

struct TerrainHill {
    glm::vec2 center;
    float radius;
    float peak;
    std::optional<glm::vec2> end{};
    float crest = 0; // Flat half-width along a ridge, in metres.
    float ruggedness = 0;
    float erosion_scale = 0;
};

enum class DailyTask { Gather, Trade, Patrol };

struct DailyRoutine {
    glm::vec2 home, work, exchange, rest;
    float start;
    DailyTask task;
};

struct ContinentData {
    glm::vec2 origin;
    float tile_size;
    std::vector<std::vector<TileData>> tiles; // tiles[z][x]
    glm::vec3 spawn;
    std::vector<GroundPatch> patches;
    std::vector<ContinentBlock> blocks;
    std::vector<Region> regions = {{RegionId{1}, "Plain", RegionType::Plain}};
    std::vector<Location> locations;
    std::vector<Road> roads;
    std::vector<TerrainHill> hills{};
    std::vector<TerrainTunnel> tunnels{};
    ContinentIdentity identity{.id = "custom", .version = 1};
    std::map<std::string, glm::vec3> anchors{};
    std::map<std::string, ShopSign> shop_signs{};
    std::vector<LandmarkLabel> labels{};
    std::vector<Foundation> foundations{};
    std::vector<CityWall> city_walls{};
    std::vector<DefenseLayout> defenses{};
    std::vector<River> rivers{};
    std::vector<glm::vec3> pilgrim_path{};
    std::uint32_t seed = 0;
    float minimum_support = 0.5F;
    std::map<std::string, DailyRoutine, std::less<>> routines{};
};

class Continent {
  public:
    // Optional application scenery, relative to spawn. Blocks participate in
    // both the continent's visible geometry and its static collision.
    explicit Continent(ContinentData data, std::span<ContinentBlock const> spawn_blocks = {});
    static Continent make_prototype(std::span<ContinentBlock const> spawn_blocks = {},
                                    bool with_patrol_house = true);
    static Continent make_present(std::filesystem::path const &server_root = "runtime/server",
                                  std::span<ContinentBlock const> spawn_blocks = {});

    static void validate_identity(ContinentIdentity const &identity);
    static Continent load(ContinentIdentity const &identity,
                          std::filesystem::path const &server_root,
                          std::span<ContinentBlock const> spawn_blocks = {});

    ContinentIdentity const &identity() const;

    GroundBounds bounds() const;

    float tile_size() const;

    // Indices preserve author order and survive moves/copies of the continent.
    // Include all blocks, including decorations that have no collision.
    struct Chunk {
        std::vector<std::size_t> blocks, hills, rivers, patches, locations, roads;
        std::vector<std::uint32_t> buildings;
        bool elevated = false;
        bool inland_water = false;
    };

    static constexpr int chunk_tiles = 16;

    float chunk_size() const { return tile_size() * chunk_tiles; }

    glm::ivec2 chunk_count() const { return chunk_count_; }

    Chunk const &chunk_at(glm::vec2 position) const;

    std::size_t columns() const;

    std::size_t rows() const;

    std::optional<TileData> tile_at(glm::vec2 position) const;

    // Stable row-major indices shared by simulation, saves and presentation.
    std::span<glm::ivec2 const> water_tiles() const { return water_tiles_; }

    int water_index(glm::ivec2 tile) const;

    glm::vec3 spawn() const;

    auto const &foundations() const { return data_.foundations; }

    auto const &rivers() const { return data_.rivers; }

    auto const &routines() const { return data_.routines; }

    auto seed() const { return data_.seed; }

    float minimum_support() const { return data_.minimum_support; }

    // Bilinear bed elevation and regional water depth in metres.
    glm::vec2 geography(glm::vec2 point) const;
    bool touches_elevation(GroundBounds bounds) const;
    bool touches_river(GroundBounds bounds) const;

    auto const &pilgrim_path() const { return data_.pilgrim_path; }

    bool touches_trail(GroundBounds area) const;
    // Nearest point on the graded trail, XZ distance in w.
    glm::vec4 trail_sample(glm::vec2 point) const;

    auto const &anchors() const { return data_.anchors; }

    auto const &shop_signs() const { return data_.shop_signs; }

    std::span<LandmarkLabel const> labels() const { return data_.labels; }

    std::span<GroundPatch const> patches() const;

    std::span<ContinentBlock const> blocks() const;
    // Indices into blocks(), in authored order, covering the square around center.
    std::span<std::size_t const> collision_candidates(glm::vec2 center, float radius) const;

    std::span<Region const> regions() const;

    std::span<Location const> locations() const;

    std::span<Road const> roads() const;

    // Nullable, non-owning queries. Results borrow this immutable continent's storage.
    Region const *region(RegionId id) const;
    Location const *location(LocationId id) const;
    Road const *road(RoadId id) const;
    Region const *region_at(glm::vec2 position) const;
    Location const *location_at(glm::vec2 position) const;
    Road const *road_at(glm::vec2 position) const;
    std::vector<RoadId> roads_from(LocationId id) const;

    // Static exterior for map layout, vegetation and distant tessellation only.
    std::span<TerrainTunnel const> tunnels() const { return data_.tunnels; }

    std::span<DefenseLayout const> defenses() const { return data_.defenses; }

    std::span<CityWall const> city_walls() const { return data_.city_walls; }

    std::span<TerrainHill const> hills() const { return data_.hills; }

    std::optional<GroundSample> exterior(glm::vec2 position) const;

    // Geographic ground height in walkable regions; does not consider platforms.
    std::optional<float> ground_height(glm::vec2 position) const;

    // Geographic tile passability, cached for navigation and collision queries.
    bool terrain_walkable(std::size_t column, std::size_t row) const;

  private:
    ContinentData data_;
    glm::ivec2 chunk_cell(glm::vec2 point) const;
    glm::ivec2 chunk_count_{};
    std::vector<Chunk> chunks_;
    std::vector<glm::ivec2> water_tiles_;
    GroundBounds trail_bounds_{};
    // Geographic walkability in row-major order, independent of query algorithms.
    std::vector<std::uint8_t> walkable_tiles_;
    std::vector<std::size_t> collision_blocks_;
    std::map<std::size_t, std::vector<std::size_t>> blocks_by_tile_;
};

} // namespace lc1
