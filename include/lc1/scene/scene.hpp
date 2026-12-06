#pragma once

#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/lights/light.hpp"
#include "lc1/scene/model.hpp"
#include "lc1/vk/render/draw-item.hpp"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace lc1::scene {

// Camera-facing emissive effects. Size is the full world-space width/height.
// Opacity uses straight alpha; sparks use a tighter radial profile.
struct Particle {
    glm::vec3 position{};
    glm::vec2 size{0.1F};
    glm::vec3 radiance{1};
    float opacity = 1;
    float rotation = 0;
    bool spark = false;
};

// Local diffuse irradiance volume. Radiance is linear RGB; zero sky emits no light.
struct DiffuseGi {
    glm::vec3 center{};
    glm::vec3 sky_radiance{};
    bool emissive_lighting = false;
};

// Linear HDR sky behind the scene. This is the colour the renderer clears to and the
// radiance the volumetric cloud layer's ambient term is built from, so the two cannot
// disagree. Scenes that never set it keep the renderer's neutral daylight default.
struct Sky {
    glm::vec3 color{0.24F, 0.42F, 0.64F};
};

// Distance haze in linear HDR space. Geometry inside start remains unchanged.
struct DistanceFog {
    glm::vec3 radiance{0.24F, 0.28F, 0.31F};
    float start = 1500;
    float end = 3500;
};

struct SceneLight {
    Light parameters;
    bool enabled = true;
};

// Persistent CPU presentation state, independent of any selected camera.
// Owns placements, model poses/playback and light parameters, but never borrowed assets.
// Returned pointers borrow scene-owned objects. Additions and removal of other entries
// preserve them; removing the object or destroying the scene invalidates its pointer.
class Scene {
  public:
    Scene();
    ~Scene();
    Scene(Scene &&) noexcept;
    Scene &operator=(Scene &&) noexcept;
    void set_diffuse_gi(std::optional<DiffuseGi> settings);
    std::optional<DiffuseGi> const &diffuse_gi() const;

    void set_sky(std::optional<Sky> sky);
    std::optional<Sky> const &sky() const;
    void set_fog(std::optional<DistanceFog> settings);
    std::optional<DistanceFog> const &fog() const;

    SceneLight *add_light(Light light);
    void remove_light(SceneLight const *light);

    Model *add_model(Model model);
    void remove_model(Model const *model);

    void update_animations(float delta_seconds);
    void set_particles(std::vector<Particle> particles);
    std::span<Particle const> particles() const;

    // Value snapshots, with unspecified collection order.
    // Subsequent scene edits cannot change them.
    std::vector<Light> lights() const;
    std::vector<DrawItem> draws(std::optional<glm::mat4> view_projection = {}) const;
    // Expanded mesh count, including hidden models.
    std::size_t draw_count() const;

  private:
    std::vector<Particle> particles_;
    std::optional<DiffuseGi> diffuse_gi_;
    std::optional<Sky> sky_;
    std::optional<DistanceFog> fog_;
    std::unordered_map<SceneLight const *, std::unique_ptr<SceneLight>> lights_;

    struct SkinResult {
        std::shared_ptr<std::vector<Vertex> const> vertices;
        std::array<glm::vec3, 2> bounds;
        bool has_tangents;
    };

    struct ModelEntry {
        Model model;
        GpuModel const *skin_source = nullptr;
        std::vector<glm::mat4> skin_matrices{};
        std::vector<SkinResult> skinned_vertices{};
    };

    std::unordered_map<Model const *, std::unique_ptr<ModelEntry>> models_;
    struct SkinningWorkers;
    mutable std::unique_ptr<SkinningWorkers> skinning_workers_;
};

} // namespace lc1::scene
