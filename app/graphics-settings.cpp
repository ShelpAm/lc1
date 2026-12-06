#include "graphics-settings.hpp"
#include "lc1/error.hpp"
#include <bit>
#include <cmath>
#include <fstream>
#include <imgui.h>
#include <rfl/yaml.hpp>

namespace lc1::app {
void validate_graphics_settings(GraphicsSettings const &s)
{
    if (!std::isfinite(s.render_scale) || s.render_scale < 0.5F || s.render_scale > 1.0F ||
        (s.msaa != 1 && s.msaa != 2 && s.msaa != 4) || s.shadow_samples < 1 ||
        s.shadow_samples > 32 || s.gi_rays < 8 || s.gi_rays > 64 ||
        !std::has_single_bit(s.gi_update_divisor) || s.gi_update_divisor > 16 ||
        s.cloud_view_steps < 8 || s.cloud_view_steps > 256 || s.cloud_light_steps < 1 ||
        s.cloud_light_steps > 16 || s.fps_limit > 1000)
        fail("invalid graphics settings: check render scale, MSAA and sample budgets");
}

GraphicsPresets read_graphics_presets(std::filesystem::path const &path)
{
    std::ifstream stream{path};
    if (!stream)
        fail("cannot read graphics presets {}", path.string());
    auto values = rfl::yaml::read<GraphicsPresets, rfl::NoExtraFields>(stream);
    if (!values)
        fail("invalid graphics presets: {}", values.error().what());
    if (!values->contains(default_graphics_preset))
        throw Error("graphics presets must include Native Performance");
    for (auto const &[name, settings] : *values)
        validate_graphics_settings(settings);
    return *values;
}

GraphicsSettings read_graphics_settings(std::filesystem::path const &path,
                                        GraphicsSettings defaults)
{
    if (!std::filesystem::exists(path))
        return defaults;
    std::ifstream stream{path};
    if (!stream)
        fail("cannot read graphics settings {}", path.string());
    auto value = rfl::yaml::read<GraphicsSettings, rfl::NoExtraFields>(stream);
    if (!value)
        fail("invalid graphics settings: {}", value.error().what());
    validate_graphics_settings(*value);
    return *value;
}

void save_graphics_settings(std::filesystem::path const &path, GraphicsSettings const &settings)
{
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path());
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream stream{temporary};
    if (!stream)
        fail("cannot write graphics settings {}", temporary.string());
    rfl::yaml::write(settings, stream);
    stream.close();
    if (!stream)
        fail("cannot finish graphics settings {}", temporary.string());
    std::filesystem::rename(temporary, path);
}

bool graphics_settings_ui(GraphicsSettings &draft, GraphicsSettings const &active,
                          GraphicsPresets const &presets, unsigned actual_msaa)
{
    bool apply = false;
    ImGui::SetNextWindowSize({400, 570}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Graphics")) {
        char const *name = "Custom";
        for (auto const &[label, settings] : presets)
            if (settings == draft)
                name = label.c_str();
        if (ImGui::BeginCombo("Preset", name)) {
            for (auto const &[label, settings] : presets)
                if (ImGui::Selectable(label.c_str(), settings == draft))
                    draft = settings;
            ImGui::EndCombo();
        }
        ImGui::SliderFloat("Render scale", &draft.render_scale, 0.5F, 1.0F, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp);
        int msaa = draft.msaa == 4 ? 2 : draft.msaa == 2 ? 1 : 0;
        if (ImGui::Combo("MSAA", &msaa,
                         "Off\0"
                         "2x\0"
                         "4x\0"))
            draft.msaa = 1U << msaa;
        ImGui::Text("Active MSAA: %ux", actual_msaa);
        ImGui::Checkbox("VSync", &draft.vsync);
        int limit = static_cast<int>(draft.fps_limit);
        if (ImGui::SliderInt("FPS limit", &limit, 0, 1000, limit == 0 ? "Unlimited" : "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.fps_limit = limit;
        ImGui::Separator();
        ImGui::Checkbox("Ray-query shadows", &draft.shadows);
        ImGui::BeginDisabled(!draft.shadows);
        int shadow_samples = static_cast<int>(draft.shadow_samples);
        if (ImGui::SliderInt("Shadow ray cap", &shadow_samples, 1, 32, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.shadow_samples = shadow_samples;
        ImGui::Checkbox("Spatial shadow filter", &draft.shadow_filter);
        ImGui::EndDisabled();
        ImGui::Checkbox("DDGI", &draft.ddgi);
        ImGui::BeginDisabled(!draft.ddgi);
        int rays = static_cast<int>(draft.gi_rays);
        if (ImGui::SliderInt("Rays per probe", &rays, 8, 64, "%d", ImGuiSliderFlags_AlwaysClamp))
            draft.gi_rays = rays;
        int divisor = std::countr_zero(draft.gi_update_divisor);
        if (ImGui::Combo("Probe update budget", &divisor,
                         "100%\0"
                         "50%\0"
                         "25%\0"
                         "12.5%\0"
                         "6.25%\0"))
            draft.gi_update_divisor = 1U << divisor;
        ImGui::EndDisabled();
        ImGui::Checkbox("Clouds", &draft.clouds);
        ImGui::BeginDisabled(!draft.clouds);
        int view_steps = static_cast<int>(draft.cloud_view_steps);
        int light_steps = static_cast<int>(draft.cloud_light_steps);
        if (ImGui::SliderInt("Cloud view steps", &view_steps, 8, 256, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.cloud_view_steps = view_steps;
        if (ImGui::SliderInt("Cloud light steps", &light_steps, 1, 16, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.cloud_light_steps = light_steps;
        ImGui::EndDisabled();
        ImGui::Checkbox("Bloom", &draft.bloom);
        ImGui::BeginDisabled(draft == active);
        apply = ImGui::Button("Apply & save");
        ImGui::SameLine();
        if (ImGui::Button("Revert"))
            draft = active;
        ImGui::EndDisabled();
    }
    ImGui::End();
    return apply;
}
} // namespace lc1::app
