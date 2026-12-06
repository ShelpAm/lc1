#include "../app/graphics-settings.hpp"
#include "lc1/error.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

void check(bool value, char const *message)
{
    if (!value)
        throw std::runtime_error(message);
}

int main()
{
    try {
        using namespace lc1;
        using namespace lc1::app;
        auto const presets = read_graphics_presets("runtime/graphics-presets.yaml");
        auto path =
            std::filesystem::temp_directory_path() /
            ("lc1-graphics-test-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".yaml");
        GraphicsSettings custom = presets.at("High");
        auto const defaults = presets.at(default_graphics_preset);
        check(read_graphics_settings(path, defaults) == defaults && defaults.render_scale == 1.0F,
              "first launch must use the native-resolution default preset");
        save_graphics_settings(path, custom);
        check(read_graphics_settings(path, defaults) == custom,
              "the default preset must not replace explicitly saved High settings");
        std::filesystem::remove(path);
        custom.render_scale = 0.63F;
        custom.msaa = 2;
        custom.shadows = false;
        custom.ddgi = true;
        custom.gi_rays = 17;
        custom.gi_update_divisor = 4;
        custom.fps_limit = 300;
        check(read_graphics_settings(path, custom) == custom,
              "missing file must keep supplied defaults");
        save_graphics_settings(path, custom);
        check(read_graphics_settings(path, {}) == custom,
              "custom settings must survive saving and loading");
        custom.clouds = false;
        save_graphics_settings(path, custom);
        check(read_graphics_settings(path, {}) == custom, "saving must replace existing settings");
        std::filesystem::remove(path);
        for (unsigned field = 0; field < 4; ++field) {
            auto invalid = custom;
            if (field == 0)
                invalid.render_scale = std::numeric_limits<float>::quiet_NaN();
            if (field == 1)
                invalid.msaa = 3;
            if (field == 2)
                invalid.gi_rays = 65;
            if (field == 3)
                invalid.gi_update_divisor = 3;
            bool rejected = false;
            try {
                validate_graphics_settings(invalid);
            }
            catch (Error const &) {
                rejected = true;
            }
            check(rejected, "invalid external settings must be rejected");
        }
        std::cout << "graphics preset parsing, custom persistence and input boundaries passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
