#pragma once

#include <unordered_map>

#include "lc1/game/continent/continent.hpp"
#include "lc1/game/terrain/terrain.hpp"
#include "lc1/game/world/ore-node.hpp"
#include "lc1/game/world/tree.hpp"

namespace lc1 {
struct TravelCorridor;

// Upright cylinder used only for horizontal character movement.
struct CharacterObstacle {
    glm::vec3 feet;
    float radius;
    float height;
};

// Borrows the tick's stable, roster-ordered body array. Each centre belongs
// to one cell. Expand queries by the largest radius to include straddlers.
class CharacterGrid {
  public:
    explicit CharacterGrid(std::span<CharacterObstacle> bodies, std::uint64_t revision = 0);

    std::uint64_t geometry_revision() const { return revision_; }

    void publish(std::size_t index, CharacterObstacle body);
    void query(GroundBounds area, std::vector<CharacterObstacle> &result) const;

  private:
    std::span<CharacterObstacle> bodies_;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> cells_;
    float radius_{};
    std::uint64_t revision_;
};

// First intersection fraction in [0, 1], including an origin inside the box.
std::optional<float> segment_box_fraction(glm::vec3 from, glm::vec3 to, glm::vec3 min,
                                          glm::vec3 max);

// Repeated physics substeps often cover exactly the same lattice cells.
struct TerrainSweepCache {
    glm::ivec3 first{}, last{};
    std::vector<TerrainTriangle> triangles;
};

// Read-only collision view. Borrows a non-null Continent, which must remain alive
// at the same address for the lifetime of the view. Geometry is never copied.
class WorldCollision {
  public:
    explicit WorldCollision(Continent const &continent, std::span<Tree const> trees = {},
                            std::span<OreNode const> ores = {}, Terrain const *terrain = nullptr,
                            std::span<CharacterObstacle const> characters = {},
                            CharacterGrid const *grid = nullptr, bool distant = false);
    WorldCollision(Continent &&) = delete;
    WorldCollision(Continent const &&) = delete;

    std::optional<TerrainEdit> shovel_stroke(glm::vec3 eye, glm::vec3 reach, bool fill) const;

    std::uint64_t geometry_revision() const { return grid_ ? grid_->geometry_revision() : 0; }

    float minimum_support() const { return continent_->minimum_support(); }

    bool distant() const { return distant_; }

    bool travel(TravelCorridor &corridor, glm::vec3 &feet, glm::vec2 displacement, float half_width,
                float height) const;
    // Solid authored blocks occlude a blade; non-solid decoration does not.
    bool segment_blocked(glm::vec3 from, glm::vec3 to, float radius, std::uint32_t ignored_tree = 0,
                         std::uint32_t ignored_ore = 0) const;

    // Swept camera clearance box against solid blocks and the terrain surface.
    float camera_fraction(glm::vec3 from, glm::vec3 to, float radius) const;

    std::optional<GroundSample> terrain_below(glm::vec3 feet, float distance, float radius) const;
    std::optional<float> ground_height(glm::vec2 position) const;

    // Highest walkable surface at XZ that is not above `feet.y`, and no farther than
    // `max_distance` below it. Terrain and walkable block tops participate. A nonzero
    // footprint radius keeps a body supported while any part of its footprint overlaps
    // a block top, which prevents falling through a plinth edge and into its side.
    std::optional<GroundSample> support_below(glm::vec3 feet, float max_distance,
                                              float footprint_radius = 0.0F) const;

    // Lowest solid underside reached by the upward sweep of a square footprint.
    // head is the current top of the character, return value is the ceiling's world Y.
    std::optional<float> ceiling_above(glm::vec3 head, float max_distance,
                                       float footprint_radius) const;

    // Resolve a newly fallen trunk or regrown ore before the first movement sweep.
    glm::vec3 lift_above_obstacles(glm::vec3 feet, float half_width, float height) const;

    // Validates the upright body against static obstacles at its current feet height.
    bool can_stand(glm::vec3 feet, float half_width, float height) const;
    bool can_fit(glm::vec3 feet, glm::vec2 half_extent, float height) const;

    // Sweeps an upright box, then slides along contact planes. The result preserves the
    // input feet height; vertical support is queried separately by the character.
    glm::vec3 move(glm::vec3 feet, glm::vec2 displacement, float half_width, float height) const;

  private:
    Continent const *continent_;
    mutable TerrainSweepCache body_cache_, support_cache_;
    std::span<CharacterObstacle const> characters_; // Borrowed for this movement only.
    CharacterGrid const *grid_; // Optional tick-local index, borrowed for this movement.
    bool distant_;
    Terrain terrain_; // Shared immutable snapshot for the duration of this query.
    std::span<OreNode const> ores_;
    std::span<Tree const> trees_; // Borrowed for the collision query. Trees outlive this view.
};

} // namespace lc1
