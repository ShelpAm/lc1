#include "graphics-settings.hpp"
#include "lc1/error.hpp"
#include <bit>
#include <cmath>
#include <fstream>
#include <imgui.h>
#include <rfl/DefaultIfMissing.hpp>
#include <rfl/yaml.hpp>

namespace lc1::app {
void validate_graphics_settings(GraphicsSettings const &s)
{
    for (float value : {s.water_absorption, s.water_scattering, s.water_waves, s.water_foam,
                        s.water_caustics, s.water_mist})
        if (!(value >= 0 && value <= 3))
            throw Error("invalid water intensity");
    if (s.water_bounces < 1 || s.water_bounces > 3 || s.water_steps > 8)
        throw Error("invalid water ray budget");
    if (!std::isfinite(s.render_scale) || s.render_scale < 0.5F || s.render_scale > 1.0F ||
        (s.msaa != 1 && s.msaa != 2 && s.msaa != 4) || s.shadow_samples < 1 ||
        s.shadow_samples > 32 || s.gi_rays < 8 || s.gi_rays > 64 ||
        !std::has_single_bit(s.gi_update_divisor) || s.gi_update_divisor > 16 ||
        s.cloud_view_steps < 8 || s.cloud_view_steps > 256 || s.cloud_light_steps < 1 ||
        s.cloud_light_steps > 16 || s.fps_limit > 1000)
        throw Error("invalid graphics settings: check render scale, MSAA and sample budgets");
}

GraphicsPresets read_graphics_presets(std::filesystem::path const &path)
{
    std::ifstream stream{path};
    if (!stream)
        throw Error("cannot read graphics presets {}", path.string());
    auto values =
        rfl::yaml::read<GraphicsPresets, rfl::NoExtraFields, rfl::DefaultIfMissing>(stream);
    if (!values)
        throw Error("invalid graphics presets: {}", values.error().what());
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
        throw Error("cannot read graphics settings {}", path.string());
    auto value =
        rfl::yaml::read<GraphicsSettings, rfl::NoExtraFields, rfl::DefaultIfMissing>(stream);
    if (!value)
        throw Error("invalid graphics settings: {}", value.error().what());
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
        throw Error("cannot write graphics settings {}", temporary.string());
    rfl::yaml::write(settings, stream);
    stream.close();
    if (!stream)
        throw Error("cannot finish graphics settings {}", temporary.string());
    std::filesystem::rename(temporary, path);
}

bool graphics_settings_ui(GraphicsSettings &draft, GraphicsSettings const &active,
                          GraphicsPresets const &presets, unsigned actual_msaa,
                          GraphicsText const &t)
{
    bool apply = false;
    ImGui::SetNextWindowSize({400, 570}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin((t.title + "###graphics_title").c_str())) {
        auto preset_name = [&](std::string const &label) -> std::string const & {
            auto it = t.presets.find(label);
            return it == t.presets.end() ? label : it->second;
        };
        char const *name = t.custom.c_str();
        for (auto const &[label, settings] : presets)
            if (settings == draft)
                name = preset_name(label).c_str();
        if (ImGui::BeginCombo((t.preset + "###graphics_preset").c_str(), name)) {
            for (auto const &[label, settings] : presets)
                if (ImGui::Selectable((preset_name(label) + "###" + label).c_str(),
                                      settings == draft))
                    draft = settings;
            ImGui::EndCombo();
        }
        ImGui::SliderFloat((t.scale + "###graphics_scale").c_str(), &draft.render_scale, 0.5F, 1.0F,
                           "%.2f", ImGuiSliderFlags_AlwaysClamp);
        int msaa = draft.msaa == 4 ? 2 : draft.msaa == 2 ? 1 : 0;
        char const *options[] = {t.off.c_str(), "2x", "4x"};
        if (ImGui::Combo("MSAA", &msaa, options, 3))
            draft.msaa = 1U << msaa;
        ImGui::Text("%s: %ux", t.active.c_str(), actual_msaa);
        ImGui::Checkbox((t.sample_shading + "###graphics_sample_shading").c_str(),
                        &draft.sample_shading);
        ImGui::Checkbox((t.vsync + "###graphics_vsync").c_str(), &draft.vsync);
        int limit = static_cast<int>(draft.fps_limit);
        if (ImGui::SliderInt((t.limit + "###graphics_limit").c_str(), &limit, 0, 1000,
                             limit == 0 ? t.unlimited.c_str() : "%d", ImGuiSliderFlags_AlwaysClamp))
            draft.fps_limit = limit;
        ImGui::Separator();
        ImGui::Checkbox((t.shadows + "###graphics_shadows").c_str(), &draft.shadows);
        ImGui::BeginDisabled(!draft.shadows);
        int shadow_samples = static_cast<int>(draft.shadow_samples);
        if (ImGui::SliderInt((t.cap + "###graphics_cap").c_str(), &shadow_samples, 1, 32, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.shadow_samples = shadow_samples;
        ImGui::Checkbox((t.filter + "###graphics_filter").c_str(), &draft.shadow_filter);
        ImGui::EndDisabled();
        ImGui::Checkbox("DDGI", &draft.ddgi);
        ImGui::BeginDisabled(!draft.ddgi);
        int rays = static_cast<int>(draft.gi_rays);
        if (ImGui::SliderInt((t.rays + "###graphics_rays").c_str(), &rays, 8, 64, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            draft.gi_rays = rays;
        int divisor = std::countr_zero(draft.gi_update_divisor);
        if (ImGui::Combo((t.budget + "###graphics_budget").c_str(), &divisor,
                         "100%\0"
                         "50%\0"
                         "25%\0"
                         "12.5%\0"
                         "6.25%\0"))
            draft.gi_update_divisor = 1U << divisor;
        ImGui::EndDisabled();
        if (ImGui::CollapsingHeader((t.water + "###graphics_water").c_str())) {
            int bounces = draft.water_bounces, steps = draft.water_steps;
            if (ImGui::SliderInt((t.interfaces + "###graphics_interfaces").c_str(), &bounces, 1, 3,
                                 "%d", ImGuiSliderFlags_AlwaysClamp))
                draft.water_bounces = bounces;
            if (ImGui::SliderInt((t.samples + "###graphics_samples").c_str(), &steps, 0, 8, "%d",
                                 ImGuiSliderFlags_AlwaysClamp))
                draft.water_steps = steps;
            auto intensity = [](char const *name, float &value) {
                ImGui::SliderFloat(name, &value, 0, 3, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            };
            intensity((t.absorption + "###graphics_absorption").c_str(), draft.water_absorption);
            intensity((t.scattering + "###graphics_scattering").c_str(), draft.water_scattering);
            intensity((t.ripples + "###graphics_ripples").c_str(), draft.water_waves);
            intensity((t.foam + "###graphics_foam").c_str(), draft.water_foam);
            intensity((t.caustics + "###graphics_caustics").c_str(), draft.water_caustics);
            intensity((t.mist + "###graphics_mist").c_str(), draft.water_mist);
            ImGui::Checkbox((t.banks + "###graphics_banks").c_str(), &draft.wet_banks);
        }
        ImGui::Checkbox((t.clouds + "###graphics_clouds").c_str(), &draft.clouds);
        ImGui::BeginDisabled(!draft.clouds);
        int view_steps = static_cast<int>(draft.cloud_view_steps);
        int light_steps = static_cast<int>(draft.cloud_light_steps);
        if (ImGui::SliderInt((t.view_steps + "###graphics_view_steps").c_str(), &view_steps, 8, 256,
                             "%d", ImGuiSliderFlags_AlwaysClamp))
            draft.cloud_view_steps = view_steps;
        if (ImGui::SliderInt((t.light_steps + "###graphics_light_steps").c_str(), &light_steps, 1,
                             16, "%d", ImGuiSliderFlags_AlwaysClamp))
            draft.cloud_light_steps = light_steps;
        ImGui::EndDisabled();
        ImGui::Checkbox((t.bloom + "###graphics_bloom").c_str(), &draft.bloom);
        ImGui::BeginDisabled(draft == active);
        apply = ImGui::Button((t.apply + "###graphics_apply").c_str());
        ImGui::SameLine();
        if (ImGui::Button((t.revert + "###graphics_revert").c_str()))
            draft = active;
        ImGui::EndDisabled();
    }
    ImGui::End();
    return apply;
}
} // namespace lc1::app
