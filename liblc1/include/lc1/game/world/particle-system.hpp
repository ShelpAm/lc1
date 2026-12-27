#pragma once
#include "lc1/game/world/environment.hpp"
#include "lc1/scene/scene.hpp"
#include <array>
#include <span>

namespace lc1 {
struct ParticleEffects {
    using Range = std::array<float, 2>;

    struct Torch {
        glm::vec3 tip;
        glm::vec3 scale;

        struct Light {
            glm::vec3 color;
            float intensity;
            float wall_intensity;
            float radius;
            float height;
        } light;
    } torch;

    struct Furnace {
        glm::vec3 scale;
    } furnace;

    struct Smoke {
        unsigned count;
        float cycles_per_second;
        glm::vec3 drift;
        Range width;
        glm::vec3 radiance;
        float opacity;
    } smoke;

    static ParticleEffects load(std::filesystem::path const &path);
};

struct TorchEmitter {
    glm::vec2 previous_tip{};
    glm::vec2 trail{};
    bool burning = false;
};

class ParticleSystem {
  public:
    explicit ParticleSystem(ParticleEffects effects) : effects_(effects) {}

    void begin_frame(float delta_seconds);
    void mist(std::span<glm::vec3 const> impacts, glm::vec3 observer);
    void spring(glm::vec3 position);
    void rapids(std::span<glm::vec3 const> points, glm::vec3 observer);
    void precipitation(glm::vec3 position, Continent const &continent, bool snow);
    scene::Light emit_torch(TorchEmitter &emitter, std::uint32_t keyid, glm::mat4 const &transform,
                            scene::FireKind kind = scene::FireKind::Torch, float strength = 1.F);

    void add_fire(scene::Fire fire) { fires_.push_back(fire); }

    void submit(scene::Scene &scene, std::span<EffectPlacement const> placements);

  private:
    ParticleEffects effects_;
    double elapsed_ = 0;
    float delta_seconds_ = 0;
    std::vector<scene::Particle> visible_;
    std::vector<scene::Fire> fires_;
};
} // namespace lc1
