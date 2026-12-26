#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/world/world-presentation.hpp"

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

namespace lc1 {
namespace {
std::string note_text(JournalText const &text, WorldSnapshot const &world, Quest const &quest,
                      QuestStage stage, std::string_view issuer)
{
    using enum QuestStage;
    switch (stage) {
    case Accepted: {
        auto const &zone = *world.party(quest.target).raid_zone();
        return format_text(text.accepted, quest.reward, zone.x, zone.z, issuer);
    }
    case Cleared:
        return text.cleared;
    case Secured:
        return format_text(text.secured, issuer);
    case Raided:
        return text.raided;
    case Lost:
        return text.lost;
    case Paid:
        return format_text(text.paid, quest.reward, issuer);
    case Shortage:
        return format_text(text.shortage, Holding::delivery_quantity, quest.reward);
    case Delivered:
        return format_text(text.delivered, quest.reward);
    case Restocked:
        return text.restocked;
    case Purchased:
        return format_text(text.purchased, Holding::wood_per_field);
    case Expanded:
        return text.expanded;
    }
    std::unreachable();
}
} // namespace

void GameUi::journal(GameUiContext const &info)
{
    auto const &text = text_.journal;
    auto const &world = info.world;
    auto const &names = info.presentation.dialogs(language_).names();
    auto const actor = world.players.at(info.player_id).character_id.value;

    // Leads are undated and local to the book. The first real entry replaces its lead.
    struct Lead {
        std::string const &title, &body;
        bool available;
    };

    bool const markets = world.campaign && !world.campaign->markets.empty();
    std::array leads{Lead{text.bounty, text.bounty_lead, markets && !world.campaign->camps.empty()},
                     Lead{text.delivery, text.delivery_lead, markets},
                     Lead{text.farm, text.farm_lead, markets}};
    enum class Section { Active, Leads, Completed, Lapsed };

    struct Entry {
        std::size_t id;
        Section section;
        std::string title;
        Quest const *quest;
    };

    std::vector<Entry> entries;
    if (world.campaign) {
        for (auto const &[i, quest] : std::views::enumerate(world.campaign->journal.value())) {
            if (quest.actor != actor)
                continue;
            auto &lead = leads[std::to_underlying(quest.kind)];
            lead.available = false;
            auto const section = !quest.closed() ? Section::Active
                                 : quest.notes.back().stage == QuestStage::Restocked
                                     ? Section::Lapsed
                                     : Section::Completed;
            auto target = quest.kind == QuestKind::Bounty
                              ? std::format("#{}", quest.target)
                              : names.character(world.character({quest.target}));
            entries.push_back({leads.size() + static_cast<std::size_t>(i), section,
                               std::format("{} · {}", lead.title, target), &quest});
        }
    }
    for (std::size_t i = 0; i < leads.size(); ++i)
        if (leads[i].available)
            entries.push_back({i, Section::Leads, leads[i].title, nullptr});
    if (entries.empty()) {
        ImGui::TextWrapped("%s", text.empty.c_str());
        return;
    }

    std::ranges::stable_sort(entries, [](Entry const &a, Entry const &b) {
        if (a.section != b.section)
            return a.section < b.section;
        return a.quest && a.quest->notes.back().hour > b.quest->notes.back().hour;
    });
    auto selected =
        std::ranges::find(entries, selected_quest_.value_or(entries.front().id), &Entry::id);
    if (selected == entries.end())
        selected = entries.begin();

    float const em = ImGui::GetFontSize();
    auto const width = ImGui::GetContentRegionAvail().x;
    auto const index_width = std::min(width * .32F, 22 * em);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{1, 1} * em);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(43, 35, 31, 255));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(95, 69, 45, 255));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(119, 84, 50, 255));
    ImGui::PushStyleColor(ImGuiCol_Separator, IM_COL32(156, 119, 72, 195));
    if (ImGui::BeginChild("journal_index", {index_width, 0}, ImGuiChildFlags_Borders)) {
        std::array headings{&text.active, &text.leads, &text.completed, &text.lapsed};
        std::optional<Section> section;
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (section != it->section) {
                if (section)
                    ImGui::Spacing();
                section = it->section;
                ImGui::TextColored({.92F, .76F, .48F, 1}, "%s",
                                   headings[std::to_underlying(*section)]->c_str());
                ImGui::Separator();
            }
            auto const pos = ImGui::GetCursorScreenPos();
            float const wrap = std::max(em, ImGui::GetContentRegionAvail().x - em);
            float const height = ImGui::CalcTextSize(it->title.c_str(), nullptr, false, wrap).y;
            ImGui::PushID(static_cast<int>(it->id));
            if (ImGui::Selectable("##entry", selected == it, 0, {0, height + .8F * em}))
                selected = it;
            ImGui::PopID();
            auto &draw = *ImGui::GetWindowDrawList();
            draw.AddText(ImGui::GetFont(), em, pos + ImVec2{.55F, .4F} * em,
                         IM_COL32(250, 238, 215, 255), it->title.c_str(), nullptr, wrap);
            if (selected == it)
                draw.AddRectFilled(pos, pos + ImVec2{.14F * em, height + .8F * em},
                                   IM_COL32(238, 191, 106, 255));
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    ImGui::SameLine();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(235, 218, 181, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(59, 42, 29, 255));
    ImGui::PushStyleColor(ImGuiCol_Separator, IM_COL32(135, 93, 54, 135));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{2.4F, 2.1F} * em);
    if (ImGui::BeginChild("journal_page", {}, ImGuiChildFlags_Borders)) {
        if (selected_quest_ != selected->id)
            ImGui::SetScrollY(0);
        auto &draw = *ImGui::GetWindowDrawList();
        auto const pos = ImGui::GetWindowPos();
        auto const size = ImGui::GetWindowSize();
        constexpr auto shade = IM_COL32(104, 62, 25, 55);
        draw.AddRectFilledMultiColor(pos, pos + size, shade, 0, shade, 0);
        draw.AddRectFilledMultiColor(pos, pos + ImVec2{em, size.y}, shade, 0, 0, shade);
        draw.AddLine(pos + ImVec2{1.1F * em, 0}, pos + ImVec2{1.1F * em, size.y},
                     IM_COL32(138, 65, 36, 95));
        auto const ribbon = pos + ImVec2{size.x - 3.2F * em, 0};
        constexpr auto red = IM_COL32(127, 49, 35, 255);
        draw.AddRectFilled(ribbon, ribbon + ImVec2{1.3F, 1.4F} * em, red);
        for (float edge : {0.F, 1.3F})
            draw.AddTriangleFilled(ribbon + ImVec2{edge, 1.4F} * em,
                                   ribbon + ImVec2{edge, 2.F} * em,
                                   ribbon + ImVec2{.65F, 1.4F} * em, red);

        ImGui::PushFont(nullptr, 21.F);
        ImGui::TextWrapped("%s", selected->title.c_str());
        ImGui::PopFont();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::PushFont(nullptr, 16.F);
        if (auto const *quest = selected->quest) {
            auto const &issuer = quest->issuer ? names.character(world.character({quest->issuer}))
                                               : text_.character.unavailable;
            for (auto const &note : quest->notes | std::views::reverse) {
                auto const day = std::floor(note.hour / 24) + 1;
                auto const minutes = static_cast<int>(std::fmod(note.hour, 24.) * 60);
                auto const date = format_text(text.date, day, minutes / 60, minutes % 60);
                ImGui::PushFont(nullptr, 13.F);
                ImGui::TextColored({.50F, .21F, .12F, 1}, "%s", date.c_str());
                ImGui::PopFont();
                ImGui::TextWrapped("%s",
                                   note_text(text, world, *quest, note.stage, issuer).c_str());
                ImGui::Spacing();
            }
        }
        else
            ImGui::TextWrapped("%s", leads[selected->id].body.c_str());
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    selected_quest_ = selected->id;
}
} // namespace lc1
