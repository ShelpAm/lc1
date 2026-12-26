#pragma once
#include "lc1/game/world/construction.hpp"

#include <compare>
#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace lc1 {
class Continent;
struct Tree;

enum class TerrainMaterial : std::uint8_t { Air, Soil, Rock, Sand, Gravel };

struct TerrainSample {
    std::int16_t density;
    TerrainMaterial material;
    bool operator==(TerrainSample const &) const = default;
};

struct ChunkCoord {
    int x, y, z;
    auto operator<=>(ChunkCoord const &) const = default;
};

// Global Brick coordinates. One pair for uniform data, otherwise X-major arrays.
struct TerrainRecord {
    int x, y, z;
    std::vector<int> density;
    std::vector<int> material;
    bool operator==(TerrainRecord const &) const = default;
};

struct TerrainEdit {
    glm::vec3 from, to;
    float radius;
    float power;
    // Air cuts material. Other values fill empty space.
    TerrainMaterial fill = TerrainMaterial::Air;
    glm::vec3 direction{0, -1, 0}; // Point brush only.
    bool require_material_change = false;
    float blend = 0; // Metres of smooth union/difference with the current surface.
};

struct TerrainTriangle {
    glm::vec3 a, b, c;
};

// Value snapshots share immutable edits. Queries borrow the world's static continent.
class Terrain {
  public:
    static constexpr float spacing = 0.25F;
    static constexpr int chunk_cells = 32;
    static constexpr int brick_cells = 8;
    static constexpr float tunnel_blend = 3 * spacing;
    static float relief(Continent const &continent, glm::vec2 position);
    static float base_density(Continent const &continent, glm::vec3 point);
    Terrain() = default;
    explicit Terrain(std::span<TerrainRecord const> records);
    std::vector<TerrainRecord> records() const;
    TerrainSample sample(Continent const &continent, glm::ivec3 point) const;
    // Returns all affected surface chunks, including neighbours that read boundary points.
    std::vector<ChunkCoord> edit(Continent const &continent, TerrainEdit const &brush);
    std::vector<TerrainTriangle> surface(Continent const &continent, ChunkCoord chunk) const;
    std::vector<TerrainTriangle> surface_cells(Continent const &continent, glm::ivec3 first,
                                               glm::ivec3 last) const;
    float lowest_edit() const;
    bool overlaps(glm::vec3 low, glm::vec3 high) const;
    // Minimum grid points of changed bricks, including neighbours sharing their low faces.
    std::vector<glm::ivec3> changed_bricks(Terrain const &previous) const;
    // Interpolated density gradient at a vertex of the tetrahedral mesh.
    glm::vec3 surface_normal(Continent const &continent, glm::vec3 position) const;
    bool operator==(Terrain const &) const = default;

    // A landscape tree with a save record is rendered and collides through Tree.
    using TreeRoots = std::set<std::pair<float, float>>;
    void sync_tree_roots(std::span<Tree const> trees);
    TreeRoots const &tree_roots() const;

    bool managed_tree(glm::vec3 p) const { return roots_ && roots_->contains({p.x, p.z}); }

    bool collapsed(std::uint32_t building) const;
    std::vector<std::uint32_t> const &ruins() const;
    void restore_ruins(Continent const &continent, std::vector<std::uint32_t> ids);

    // Immutable world geometry shared with character, camera and projectile queries.
    std::span<BuildBox const> structures() const
    {
        if (!structures_)
            return {};
        return *structures_;
    }

    void set_structures(std::vector<BuildBox> boxes)
    {
        structures_ = std::make_shared<std::vector<BuildBox> const>(std::move(boxes));
    }

    bool empty() const { return !data_; }

  private:
    std::shared_ptr<std::vector<BuildBox> const> structures_;
    std::shared_ptr<TreeRoots const> roots_;
    std::shared_ptr<std::vector<std::uint32_t> const> ruins_;
    struct Data;
    std::shared_ptr<Data const> data_;
};
} // namespace lc1
