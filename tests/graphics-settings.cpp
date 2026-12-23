#include "../lc1/graphics-settings.hpp"
#include "support/check.hpp"
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>

namespace tests {
using namespace lc1;
using namespace lc1::app;

struct SettingsFile {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        std::format("lc1-graphics-test-{}.yaml",
                    std::chrono::steady_clock::now().time_since_epoch().count());

    ~SettingsFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

void graphics_presets()
{
    auto const presets = read_graphics_presets("runtime/client/graphics-presets.yaml");
    SettingsFile const file;
    auto const &defaults = presets.at(default_graphics_preset);
    check(read_graphics_settings(file.path, defaults) == defaults && defaults.render_scale == 1.0F,
          "first launch must use the native-resolution default preset");
    auto const &high = presets.at("High");
    save_graphics_settings(file.path, high);
    check(read_graphics_settings(file.path, defaults) == high,
          "the default preset must not replace explicitly saved High settings");
}

void settings_round_trip()
{
    SettingsFile const file;
    auto const &path = file.path;
    GraphicsSettings const defaults{.render_scale = 1.0F, .msaa = 1};
    GraphicsSettings custom{.render_scale = 0.63F,
                            .msaa = 2,
                            .sample_shading = true,
                            .shadows = false,
                            .ddgi = true,
                            .gi_rays = 17,
                            .gi_update_divisor = 4,
                            .clouds = true,
                            .fps_limit = 300,
                            .water_bounces = 3,
                            .water_steps = 7,
                            .water_scattering = .22F,
                            .water_mist = .6F,
                            .wet_banks = false};
    check(read_graphics_settings(path, defaults) == defaults,
          "first launch uses supplied defaults");
    check(read_graphics_settings(path, custom) == custom, "missing file keeps custom defaults");
    std::ofstream{path} << "msaa: 2\n";
    auto const legacy = read_graphics_settings(path, custom);
    check(legacy.msaa == 2 && !legacy.sample_shading,
          "legacy settings preserve MSAA and default to pixel shading");
    save_graphics_settings(path, custom);
    check(read_graphics_settings(path, defaults) == custom, "saved settings override defaults");
    custom.clouds = false;
    custom.sample_shading = false;
    save_graphics_settings(path, custom);
    check(read_graphics_settings(path, defaults) == custom, "saving replaces existing settings");
}

void invalid_settings()
{
    auto const rejects = [](GraphicsSettings settings, std::string_view message) {
        try {
            validate_graphics_settings(settings);
        }
        catch (Error const &) {
            return;
        }
        throw Error("{}", message);
    };
    validate_graphics_settings({});
    rejects({.render_scale = std::numeric_limits<float>::quiet_NaN()}, "NaN render scale accepted");
    rejects({.water_bounces = 4}, "unbounded water paths accepted");
    rejects({.water_steps = 9}, "excessive scattering budget accepted");
    rejects({.water_foam = -1}, "negative foam accepted");
    rejects({.msaa = 3}, "unsupported MSAA accepted");
    rejects({.gi_rays = 65}, "excessive GI ray count accepted");
    rejects({.gi_update_divisor = 3}, "non-power-of-two GI update divisor accepted");
}
} // namespace tests
