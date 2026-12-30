#pragma once

#include "lc1/game/terrain/hydrology.hpp"
#include "lc1/game/world/building-models.hpp"
#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/scene/scene.hpp"

#include "lc1/vk/render/material.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"
#include "lc1/vk/resources/gpu-texture.hpp"

#include <array>

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace lc1 {

class Continent;
class Device;
class GpuTexture;

// GPU snapshot, divided into 16 x 16 tile chunks (256 m at the current scale).
// Ground follows tile/patch edges and refines locally for blended road borders.
// An observer enables distance-based streaming. Offline captures can request full detail.
// Device, GpuTexture and the forest and building assets must outlive it.
class ContinentView {
  public:
    ContinentView(Device const &device, GpuTexture const &texture, Continent const &continent,
                  std::optional<glm::vec3> observer = {}, ForestModels forest = {},
                  BuildingModels models = {});
    ~ContinentView();
    // The view owns dynamic placements in this Scene. Returns true once this focus
    // has no pending LOD changes or GPU uploads.
    bool stream(scene::Scene &scene, Terrain const &terrain, std::span<scene::Model *> placements,
                glm::vec3 observer, std::optional<glm::vec3> camera = {});
    void animate_wildlife(std::span<scene::Model *> placements, glm::vec3 observer,
                          float delta_seconds, double hour);
    void sync_water(scene::Scene &scene, std::shared_ptr<WaterSurface const> const &water,
                    float delta_seconds = 0);
    void set_grass_density(int density);
    std::size_t grass_capacity_slack() const;
    ContinentView(ContinentView const &) = delete;
    ContinentView &operator=(ContinentView const &) = delete;
    ContinentView(ContinentView &&) = delete;
    ContinentView &operator=(ContinentView &&) = delete;

    struct GrassBatch {
        std::size_t draw_index;
        int level; // 1..8; each group contributes roughly 25% of the default density.
    };

    // Fixed placements (including animated wildlife) or all draws for offline captures.
    std::span<scene::Model const> draw_items() const;
    void sync_terrain(scene::Scene &scene, Terrain const &terrain,
                      std::span<scene::Model *> placements);
    std::span<GrassBatch const> grass_batches() const;

  private:
    // The session owns both dependencies for the duration of the view.
    Device const *device_;
    Continent const *continent_;
    std::optional<Terrain> displayed_;

    struct GroundBatch {
        glm::vec2 min, max;
        std::size_t draw;
    };

    std::vector<GroundBatch> ground_batches_;
    std::array<std::unique_ptr<GpuTexture>, 3> ground_textures_;
    std::vector<std::pair<std::size_t, std::uint32_t>> buildings_;
    void sync_buildings(scene::Scene &scene, Terrain const &terrain,
                        std::span<scene::Model *> placements);
    std::unique_ptr<scene::GpuModel> rubble_;
    scene::Model *rubble_draw_ = nullptr;
    std::shared_ptr<WaterSurface const> water_;
    std::unique_ptr<scene::GpuModel> water_model_;

    struct RegionalPage {
        struct Point {
            int slot;
            float bed;
            WaterStencil stencil;
        };

        std::vector<Point> points;
        scene::Model *model; // Borrowed from the scene until water detaches.
        glm::ivec2 chunk;
        bool pending = true;
    };

    std::vector<RegionalPage> regional_water_;
    std::vector<scene::Model *> water_draws_;
    std::map<std::pair<int, int>, std::shared_ptr<WaterGrid const>> water_grids_;
    float water_time_ = 0;
    float water_blend_ = 1;
    MaterialInfo water_material_;
    MaterialInfo ground_material_;
    MaterialInfo material_;
    std::vector<std::unique_ptr<scene::GpuModel>> models_;
    // Placements borrow the owned models and material_ until this view is destroyed.
    std::vector<scene::Model> draws_;
    std::vector<GrassBatch> grass_batches_;
    struct Stream;
    std::unique_ptr<Stream> stream_;
};

} // namespace lc1
