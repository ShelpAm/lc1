#pragma once
#include <cstdint>

namespace lc1 {
// User quality choices. Scene lighting/weather remain scene-owned.
struct GraphicsSettings {
    float render_scale = 1.0F;
    std::uint32_t msaa = 4;
    bool shadows = true;
    std::uint32_t shadow_samples = 32; // Upper bound on each light's authored sample count.
    bool shadow_filter = true;
    bool ddgi = true;
    std::uint32_t gi_rays = 64;
    std::uint32_t gi_update_divisor = 1;
    bool clouds = true;
    std::uint32_t cloud_view_steps = 48;
    std::uint32_t cloud_light_steps = 6;
    bool bloom = true;
    bool vsync = false;
    std::uint32_t fps_limit = 0;
    bool operator==(GraphicsSettings const &) const = default;
};
} // namespace lc1
