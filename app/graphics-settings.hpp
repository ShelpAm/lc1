#pragma once
#include "lc1/vk/render/graphics-settings.hpp"
#include <filesystem>
#include <map>
#include <string>

namespace lc1::app {
inline constexpr auto default_graphics_preset = "Native Performance";
using GraphicsPresets = std::map<std::string, GraphicsSettings>;
GraphicsPresets read_graphics_presets(std::filesystem::path const &path);
GraphicsSettings read_graphics_settings(std::filesystem::path const &path,
                                        GraphicsSettings defaults);
void save_graphics_settings(std::filesystem::path const &path, GraphicsSettings const &settings);
void validate_graphics_settings(GraphicsSettings const &settings);
// Returns true only on Apply; the caller owns the editable and active values.
bool graphics_settings_ui(GraphicsSettings &draft, GraphicsSettings const &active,
                          GraphicsPresets const &presets, unsigned actual_msaa);
} // namespace lc1::app
