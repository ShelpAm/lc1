#pragma once

#include "lc1/game/ui/translations.hpp"
#include <imgui.h>

namespace lc1 {
inline constexpr ImVec4 accent{0.83F, 0.69F, 0.43F, 1.0F};

float ui_scale();
void panel_heading(char const *title);

template <class... Args> void show_text(std::string_view pattern, Args const &...args)
{
    ImGui::TextUnformatted(format_text(pattern, args...).c_str());
}

} // namespace lc1
