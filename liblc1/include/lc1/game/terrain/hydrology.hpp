#pragma once
#include "lc1/game/simulation-settings.hpp"

#include "lc1/game/terrain/terrain.hpp"

#include <array>
#include <glm/gtx/hash.hpp>
#include <limits>
#include <unordered_map>

namespace lc1 {

// One contiguous wet interval in a column. Coordinates in grid units, depth in metres.
struct WaterColumn {
    int x, y, z;
    double depth;
    float discharge_x{}, discharge_z{}; // Horizontal discharge per unit width (m²/s).
    bool operator==(WaterColumn const &) const = default;
};

struct BasinWater {
    double groundwater = 0; // Drainable water and snow water equivalent, both in m³.
    double snow = 0;
    bool operator==(BasinWater const &) const = default;
};

struct WaterState {
    std::uint64_t elapsed_ns = 0;
    std::uint64_t step = 0;
    double remainder = 0;
    double vapor = 0;
    std::vector<double> runoff{};
    std::vector<WaterColumn> columns{};
    std::vector<BasinWater> reserves{};
    double weather_seconds = 0;
    std::vector<double> regional_depths{};
};

// Compact presentation snapshot. The solver and saves retain double precision.
struct RegionalWater {
    std::int32_t depth_mm;
    std::int16_t x_cm_s, z_cm_s;
    bool operator==(RegionalWater const &) const = default;
};

// The four atlas corners of a point, cached for the lifetime of a render page.
struct WaterStencil {
    WaterStencil(Continent const &land, glm::vec2 point);
    glm::vec3 sample(std::span<RegionalWater const> water) const;
    std::array<int, 4> indices{};
    glm::vec4 weights{};
};

struct WaterSurface {
    std::vector<RegionalWater> regional;
    HydrologySettings settings;
    bool raining = false;
    float freezing_height = 0;

    bool snowing(float height) const { return raining && height >= freezing_height; }

    std::vector<WaterColumn> columns;
    std::vector<glm::vec3> springs;
    std::vector<glm::vec3> rapids;
    std::vector<glm::vec2> velocity; // Mean horizontal transport in m/s, aligned with columns.
    std::vector<glm::vec4> damp;     // Last waterline XYZ and remaining wetness.
    std::vector<glm::vec3> impacts;
    std::vector<bool> exposed; // Sky-connected columns in the same order as columns.
    float depth_at(glm::vec3 point) const;
    float depth_at(Continent const &land, glm::vec3 point) const;
};

class Hydrology {
  public:
    void load(Continent const &land, Terrain const &terrain, WaterState const &saved,
              HydrologySettings settings = {}, WeatherSettings weather = {},
              WorldSettings clock = {});
    void update(Continent const &land, Terrain const &terrain, float seconds);
    void reshape(Continent const &land, Terrain const &terrain, Terrain const &previous = {});
    WaterState save() const;

    bool pristine() const
    {
        return generated_ && weather_seconds_ == 0 && step_ == 0 && remainder_ == 0;
    }

    auto const &surface() const { return surface_; }

  private:
    struct Span {
        int bottom, ceiling;
        bool regional = false;
    };

    struct Basin {
        float elevation;
        int outlet;
        std::vector<glm::ivec3> rain_cells;
        int lowest_vent = std::numeric_limits<int>::max();
        int upstream_tiles = 0;
        int water_tiles = 0;
    };

    Span interval(Continent const &land, Terrain const &terrain, glm::ivec3 point);

    struct Spring {
        glm::ivec3 vent;
        int basin;
        float rate;
        std::vector<glm::ivec3> outlets;
    };

    std::vector<Spring> springs_;
    std::vector<glm::vec3> flowing_;
    std::vector<glm::vec3> rapids_;
    std::unordered_map<glm::ivec3, float> damp_;
    std::vector<glm::vec3> impacts_;
    void publish();
    void update_climate();
    void weather();
    double regional_depth(WaterStencil const &stencil) const;
    void return_water(WaterStencil const &stencil, double volume);
    void regional_flow(double seconds);
    std::vector<int> advance_interior(double step_seconds);
    void flow(Continent const &land, Terrain const &terrain, double step_seconds);
    std::unordered_map<glm::ivec3, Span> spans_;

    struct Column {
        double depth{};
        glm::vec2 transport{};
        int previous_top = std::numeric_limits<int>::max();
    };

    struct Cell {
        glm::ivec3 p;
        int ceiling;
        Column column;
        // Solid samples above the floor on each face, invalidated by terrain edits.
        int blocked[4]{};
    };

    // Ordered by X, Z, Y. Transfers into dry cells join only after the sweep.
    std::vector<Cell> cells_;
    std::unordered_map<glm::ivec3, Column> pending_;
    Column *find_column(glm::ivec3 p);
    void merge_pending(Continent const &land, Terrain const &terrain);
    std::unordered_map<glm::ivec2, int> edited_top_;

    struct Reach {
        double bed, depth;
        int basin;
        double change{};
        glm::vec2 velocity{};
    };

    struct Face {
        int from, to; // Negative destinations encode the receiving ocean basin as ~index.
        glm::vec2 direction;
        std::vector<float> crests{}; // Cross-section of a player-built embankment.
    };

    struct Intake {
        glm::ivec3 floor;
        WaterStencil source;
        float bed;
        bool lateral;
    };

    double reach_size_ = 0;
    std::vector<Reach> reaches_;
    std::vector<Face> faces_;
    std::vector<Intake> intakes_;
    std::unordered_map<glm::ivec2, float> raised_;
    std::vector<Basin> basins_;
    int width_ = 0;
    HydrologySettings settings_;
    WeatherSettings weather_;
    WorldSettings clock_;
    double weather_seconds_ = 0;
    double sea_temperature_ = 0;
    double evaporation_factor_ = 0;
    std::vector<BasinWater> reserves_;
    std::uint64_t elapsed_ns_ = 0;
    std::uint64_t step_ = 0;
    double remainder_ = 0;
    double vapor_ = 0;
    bool raining_ = false;
    bool generated_ = false;
    std::vector<double> runoff_;
    std::shared_ptr<WaterSurface const> surface_;
};
} // namespace lc1
