#include "lc1/scene/pbr-material.hpp"
#include "lc1/error.hpp"

#include <cmath>

namespace lc1::scene {

void PbrParameters::validate() const
{
    auto unit = [](float value) { return value >= 0.0F && value <= 1.0F; };
    if (!unit(base_color_factor.r) || !unit(base_color_factor.g) || !unit(base_color_factor.b) ||
        !unit(base_color_factor.a) || !unit(metallic_factor) || !unit(roughness_factor) ||
        !unit(occlusion_strength) || !std::isfinite(normal_scale) || normal_scale < 0.0F ||
        !std::isfinite(emissive_factor.r) || !std::isfinite(emissive_factor.g) ||
        !std::isfinite(emissive_factor.b) || glm::any(glm::lessThan(emissive_factor, glm::vec3{0})))
        throw Error("invalid PBR material factors");
}

} // namespace lc1::scene
