#include "lc1/game/world/particle-system.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/terrain/terrain.hpp"
#include "lc1/scene/lights/sphere-light.hpp"
#include "presentation-yaml.hpp"
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <utility>

namespace lc1 {
namespace {
// Stable variation for each effect, independent of render order.
glm::vec4 samples(std::uint32_t sequence, std::uint32_t seed)
{
    glm::vec4 result;
    for (int axis = 0; axis < 4; ++axis) {
        auto hash = sequence * 747796405U + seed * 2891336453U +
                    static_cast<std::uint32_t>(axis) * 277803737U;
        hash = ((hash >> ((hash >> 28U) + 4U)) ^ hash) * 277803737U;
        hash = (hash >> 22U) ^ hash;
        result[axis] = static_cast<float>(hash & 0xffffffU) / 16777216.0F;
    }
    return result;
}
} // namespace

ParticleEffects ParticleEffects::load(std::filesystem::path const &path)
{
    auto effects = read_presentation_yaml<ParticleEffects>(path);
    for (auto const scale : {effects.torch.scale, effects.furnace.scale})
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(scale[i]) || scale[i] <= 0)
                throw Error("{}: fire scale must be finite and positive", path.string());
    auto const &width = effects.smoke.width;
    if (!(width[0] > 0 && width[1] >= width[0] && std::isfinite(width[1])))
        throw Error("{}: invalid smoke width", path.string());
    return effects;
}

void ParticleSystem::rapids(std::span<glm::vec3 const> points, glm::vec3 observer)
{
    for (auto p : points) {
        if (glm::distance(p, observer) > 90.F)
            continue;
        auto const random =
            samples(static_cast<unsigned>(int(p.x * 8)), static_cast<unsigned>(int(p.z * 8)));
        float const t = glm::fract(elapsed_ * 2.4F + random.x);
        float const size = 0.11F + random.y * 0.23F;
        visible_.push_back(
            {.position = p + glm::vec3{(random.z - .5F) * t * .35F, 0.8F * t - 0.85F * t * t,
                                       (random.w - .5F) * t * .35F},
             .size = {size, size * 0.78F},
             .radiance = {0.55F, 0.81F, 0.9F},
             .opacity = 0.7F * (1 - t)});
    }
}

void ParticleSystem::mist(std::span<glm::vec3 const> impacts, glm::vec3 observer)
{
    for (auto p : impacts) {
        if (glm::distance(p, observer) > 100.F)
            continue;
        for (unsigned i = 0; i < 3; ++i) {
            auto const seed = samples(static_cast<unsigned>(int(p.x * 8)) + i,
                                      static_cast<unsigned>(int(p.z * 8)));
            float const t = glm::fract(elapsed_ * (.37F + .17F * seed.x) + seed.y);
            // A short ballistic splash travels through the longer-lived mist.
            float const phase = glm::fract(elapsed_ * (1.7F + seed.z) + seed.w);
            float const angle = seed.y * glm::two_pi<float>();
            float const radius = phase * (.25F + .65F * seed.x);
            float const height = 4.F * phase * (1.F - phase) * (.22F + .48F * seed.w);
            float const drop = .065F + .085F * seed.z;
            visible_.push_back({.position = p + glm::vec3{radius * std::cos(angle), height,
                                                          radius * std::sin(angle)},
                                .size = {drop, drop * (1.F + std::abs(2.F * phase - 1.F))},
                                .radiance = {.58F, .76F, .81F},
                                .opacity = .52F * (1 - phase),
                                .mist = true});
            float const width = .6F + t * (1.4F + seed.z);
            auto const wind = glm::vec3{.6F + seed.w, .85F + seed.z, seed.x - .5F};
            visible_.push_back({.position = p + t * wind,
                                .size = {width, width * .82F},
                                .radiance = {.4F, .57F, .61F},
                                .opacity = .08F * glm::sin(t * glm::pi<float>()),
                                .rotation = seed.x + t,
                                .mist = true});
        }
    }
}

void ParticleSystem::spring(glm::vec3 position)
{
    for (unsigned i = 0; i < 70; ++i) {
        auto const random = samples(i, 417);
        float const phase = glm::fract(random.x + elapsed_ * (1.2F + random.y));
        float const angle = random.z * glm::two_pi<float>();
        float const radius = (0.07F + phase * 0.45F) * random.w;
        float const rise = 4 * phase * (1 - phase) * (0.08F + random.y * 0.24F);
        float const size = 0.035F + random.w * 0.055F;
        visible_.push_back({.position = position + glm::vec3{radius * std::cos(angle), rise,
                                                             radius * std::sin(angle)},
                            .size = {size, size * 1.6F},
                            .radiance = {0.42F, 0.72F, 0.84F},
                            .opacity = 0.66F * (1 - phase)});
    }
}

void ParticleSystem::precipitation(glm::vec3 position, Continent const &continent, bool snow)
{
    // Stable world-space cells avoid moving the shower with the camera.
    float const fall = elapsed_ * (snow ? .09F : 1.F);
    auto const center = glm::ivec2(glm::floor(glm::vec2(position.x, position.z)));
    for (int x = center.x - 12; x <= center.x + 12; ++x)
        for (int z = center.y - 12; z <= center.y + 12; ++z) {
            auto const random = samples(static_cast<unsigned>(x) * 7919U + static_cast<unsigned>(z),
                                        continent.seed());
            glm::vec3 const p{x + random.x, position.y + 14.F * glm::fract(random.y - fall) - 2.F,
                              z + random.z};
            if (p.y < Terrain::relief(continent, {p.x, p.z}))
                continue;
            if (snow) {
                float const drift = .32F * std::sin(elapsed_ + random.z * glm::two_pi<float>());
                float const size = .04F + .05F * random.w;
                visible_.push_back({.position = p + glm::vec3{drift, 0, 0},
                                    .size = {size, size},
                                    .radiance = {.81F, .88F, 1.F},
                                    .opacity = .8F});
                continue;
            }
            visible_.push_back({.position = p,
                                .size = {0.022F, 0.34F},
                                .radiance = {0.42F, 0.53F, 0.62F},
                                .opacity = 0.34F,
                                .rotation = 0.12F});
        }
}

void ParticleSystem::begin_frame(float delta_seconds)
{
    elapsed_ += delta_seconds;
    delta_seconds_ = delta_seconds;
    visible_.clear();
    fires_.clear();
}

scene::Light ParticleSystem::emit_torch(TorchEmitter &emitter, std::uint32_t keyid,
                                        glm::mat4 const &transform, scene::FireKind kind,
                                        float strength)
{
    auto const &def = effects_.torch;
    auto const tip = glm::vec3{transform * glm::vec4{def.tip, 1}};
    bool const wall = kind == scene::FireKind::WallTorch;
    if (delta_seconds_ > 0) {
        if (!wall) {
            glm::vec2 const horizontal{tip.x, tip.z};
            if (emitter.burning) {
                // Advect the base with the hand and let the tip of the plume lag behind it.
                constexpr float response = .065F;
                auto const velocity = (horizontal - emitter.previous_tip) / delta_seconds_;
                emitter.trail = glm::mix(emitter.trail, -velocity * response,
                                         1.F - std::exp(-delta_seconds_ / response));
                constexpr float max_trail = .22F;
                if (auto const length = glm::length(emitter.trail); length > max_trail)
                    emitter.trail *= max_trail / length;
            }
            emitter.previous_tip = horizontal;
        }
        emitter.burning = true;
    }
    auto const phase = samples(keyid, static_cast<std::uint32_t>(kind)).x;
    if (emitter.burning)
        add_fire({.position = tip,
                  .kind = kind,
                  .scale = def.scale,
                  .trail = emitter.trail,
                  .strength = strength,
                  .phase = phase});

    double const t = elapsed_ + phase * glm::two_pi<float>();
    float const flicker = 1.F + .07F * std::sin(t * 9.1) + .04F * std::sin(t * 15.7);
    float const intensity = wall ? def.light.wall_intensity : def.light.intensity;
    return to_light(scene::SphereLight{
        .base = {.color = def.light.color, .intensity = intensity * strength * flicker},
        .position = tip + glm::vec3{0, def.light.height, 0},
        .radius = def.light.radius,
        .shadow_sample_count = 2});
}

void ParticleSystem::submit(scene::Scene &scene, std::span<EffectPlacement const> placements)
{
    for (auto const &placement : placements) {
        if (placement.effect == StationaryEffect::Furnace) {
            add_fire({.position = placement.position,
                      .kind = scene::FireKind::Furnace,
                      .scale = effects_.furnace.scale});
            continue;
        }
        auto const &def = effects_.smoke;
        // Sparse smoke shares the sorted transparent pass, with no emissive light.
        for (unsigned i = 0; i < def.count; ++i) {
            float const phase = glm::fract(elapsed_ * def.cycles_per_second +
                                           static_cast<float>(i) / static_cast<float>(def.count));
            float const width = std::lerp(def.width[0], def.width[1], phase);
            visible_.push_back({
                .position =
                    placement.position + glm::vec3{phase * def.drift.x, 0.3F + phase * def.drift.y,
                                                   std::sin(phase * 5) * def.drift.z},
                .size = {width, width * 1.4F},
                .radiance = def.radiance,
                .opacity = def.opacity * (1 - phase) * (1 - phase),
                .rotation = phase * 0.3F,
            });
        }
    }
    scene.set_fires(std::move(fires_), elapsed_);
    scene.set_particles(std::move(visible_));
}
} // namespace lc1
