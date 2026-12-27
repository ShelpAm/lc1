#include "lc1/game/world/environment.hpp"
#include "lc1/scene/scene.hpp"
#include <cmath>
#include <numbers>
#include <utility>

namespace lc1 {
float EnvironmentZone::weight(glm::vec3 position) const
{
    return 1.0F - glm::smoothstep(inner_radius, outer_radius,
                                  glm::distance(glm::vec2{position.x, position.z}, center));
}

Environment::Environment(EnvironmentDefinition definition)
    : definition_(std::move(definition)), fog_(definition_.fog)
{
}

void Environment::update(double hour, double simulation_seconds, glm::vec3 position,
                         scene::SceneLight &sun, scene::Scene &scene)
{
    // At 06:00 the sun rises in +X, reaches its zenith at noon and sets at 18:00.
    auto const angle = (hour - 6.0) * std::numbers::pi / 12.0;
    auto const altitude = static_cast<float>(std::sin(angle));
    sun.parameters.direction = glm::vec3{-static_cast<float>(std::cos(angle)), -altitude, 0.0F};
    torch_strength_ = 1.F - glm::smoothstep(-0.05F, 0.15F, altitude);
    bool const night = altitude < 0;
    auto const &light = night ? definition_.moonlight : definition_.daylight;
    if (night)
        sun.parameters.direction = -sun.parameters.direction;
    bool const directional = sun.enabled;
    sun.parameters.color = light.color;
    sun.parameters.intensity = light.intensity * std::abs(altitude);
    sun.enabled = sun.enabled && sun.parameters.intensity > 0;
    // The visible sky follows the same sun the cloud layer is lit by: daylight blue
    // towards noon, a warm band while the sun crosses the horizon, and near-black at
    // night. A flat painted colour is what made the layer look pasted on.
    auto const rise = glm::smoothstep(0.0F, 0.28F, altitude);
    auto const twilight =
        glm::smoothstep(-0.10F, 0.05F, altitude) * (1.0F - glm::smoothstep(0.10F, 0.28F, altitude));
    auto const &sky = definition_.sky;
    scene.set_sky(
        scene::Sky{.color = sky.night + sky.day * rise + sky.twilight * (0.55F * twilight),
                   .elapsed_seconds = static_cast<float>(simulation_seconds)});
    auto const sun_height = std::max(altitude, 0.F);
    scene.set_fog(fog_.enabled
                      ? std::optional{scene::DistanceFog{.radiance = fog_.radiance * sun_height,
                                                         .start = fog_.start,
                                                         .end = fog_.end}}
                      : std::nullopt);
    scene.set_diffuse_gi(scene::DiffuseGi{
        .center = position + glm::vec3{0, 6, 0},
        .sky_radiance = directional ? definition_.moonlight.sky_radiance * (1.F - rise) +
                                          definition_.daylight.sky_radiance * sun_height
                                    : glm::vec3{0}});
}
} // namespace lc1
