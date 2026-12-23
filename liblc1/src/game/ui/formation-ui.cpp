#include "lc1/game/player/player-view.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <glm/glm.hpp>
#include <imgui.h>

namespace lc1 {
void GameUi::command_panel(GameUiContext const &info, Continent const &continent,
                           GameInputRouter const &router, glm::vec2 cursor,
                           PlayerControls &controls, bool keyboard, bool mouse)
{
    auto const &leader = info.world.player(info.player_id);
    auto const &party = info.world.party(leader.party_id);
    auto const &groups = party.formations();
    auto const &text = text_.formation;
    auto const &names = info.presentation.dialogs(language_).names();
    auto const &camera = info.player_view.camera();
    auto const viewport = info.window.window_size();
    auto const vp = camera.view_projection_matrix();
    auto project = [&](glm::vec3 point) -> std::optional<glm::vec2> {
        auto const clip = vp * glm::vec4{point, 1};
        if (clip.w <= 0)
            return {};
        return (glm::vec2{clip.x, -clip.y} / clip.w + 1.F) * .5F * viewport;
    };
    auto pick = [&](glm::vec2 pixel) -> std::optional<glm::vec2> {
        if (auto hit = info.player_view.ground_target(pixel, viewport, leader.pose.position().y))
            return glm::vec2{hit->x, hit->z};
        return {};
    };
    auto send = [&](FormationRequest request) {
        request.number = group_;
        controls.formation_orders.push_back(std::move(request));
    };
    auto const pos = leader.pose.position();
    auto const aim = camera.heading();
    auto const yaw = glm::degrees(std::atan2(-aim.x, -aim.z));
    auto const point = glm::vec2{pos.x, pos.z} + glm::vec2{aim.x, aim.z} * 10.F;
    auto eligible = [&](CharacterId id) {
        return !info.world.character(id).dead &&
               std::ranges::none_of(info.world.players,
                                    [&](auto const &p) { return p.second.character_id == id; });
    };
    std::erase_if(selected_soldiers_, [&](auto id) {
        return !party.has_member(CharacterId{id}) || !eligible(CharacterId{id});
    });
    auto select = [&](unsigned number) {
        group_ = number;
        selected_soldiers_.clear();
        for (auto const &g : groups)
            if (!number || number == g.number)
                selected_soldiers_.insert(selected_soldiers_.end(), g.members.begin(),
                                          g.members.end());
    };
    if (keyboard) {
        for (unsigned i = 0; i <= 9; ++i)
            if (router.pressed(static_cast<GameAction>(int(GameAction::Group0) + i)))
                select(i);
        for (int i = 0; i < 5; ++i)
            if (router.pressed(static_cast<GameAction>(int(GameAction::MovementOrders) + i)))
                command_page_ = i;
    }
    ImGui::SetNextWindowSize(
        {std::min(485.F, viewport.x * .8F), std::min(565.F, viewport.y * .82F)},
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({20, std::min(145.F, viewport.y * .12F)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin((text.title + "###army").c_str(), &commanding_,
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    if (party.leader() != CharacterId{leader.keyid} || leader.dead) {
        ImGui::TextUnformatted(text.leader_only.c_str());
        ImGui::End();
        return;
    }
    auto const button_width = [](int columns) {
        return (ImGui::GetContentRegionAvail().x -
                (columns - 1) * ImGui::GetStyle().ItemSpacing.x) /
               columns;
    };
    float const number_width = button_width(10);
    for (unsigned i = 0; i <= 9; ++i) {
        if (i)
            ImGui::SameLine();
        if (i == group_)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        bool const pressed =
            ImGui::Button((i ? std::to_string(i) : text.all).c_str(), {number_width, 0});
        if (i == group_)
            ImGui::PopStyleColor();
        if (pressed)
            select(i);
    }
    auto const current =
        std::ranges::find_if(groups, [&](auto const &g) { return !group_ || g.number == group_; });
    Formation const *group = current == groups.end() ? nullptr : &*current;
    if (!group)
        ImGui::TextWrapped("%s", text.empty.c_str());
    for (auto const &g : groups) {
        if (group_ && group_ != g.number)
            continue;
        ImGui::TextUnformatted(
            format_text(text.stats, g.number, g.members.size(), 100 * g.morale, 100 * g.training)
                .c_str());
        ImGui::TextDisabled("%s  /  %s", text.shapes[std::to_underlying(g.shape)].c_str(),
                            g.routing ? text.route.c_str()
                                      : text.orders[std::to_underlying(g.order)].c_str());
        if (g.commander) {
            ImGui::SameLine();
            ImGui::TextUnformatted(
                names.character(info.world.character(CharacterId{g.commander})).c_str());
        }
    }
    ImGui::Separator();
    float const tab_width = button_width(5);
    float const command_width = button_width(3);
    auto button = [](std::string const &label, bool active, float width) {
        if (active)
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.09F, .42F, .43F, 1});
        bool pressed = ImGui::Button(label.c_str(), {width, 0});
        if (active)
            ImGui::PopStyleColor();
        return pressed;
    };
    for (int i = 0; i < 5; ++i) {
        if (i)
            ImGui::SameLine();
        if (button(text.tabs[i], command_page_ == i, tab_width))
            command_page_ = i;
    }
    ImGui::Spacing();
    using enum FormationAction;
    ImGui::BeginDisabled(group_ && !group);
    if (command_page_ == 0 || command_page_ == 2) {
        int drawn = 0;
        for (int i = 0; i < 9; ++i) {
            if ((i >= 3 && i <= 6) != (command_page_ == 2))
                continue;
            if (drawn++ % 3)
                ImGui::SameLine();
            auto const order = static_cast<FormationOrder>(i);
            if (button(text.orders[i], group && group->order == order, command_width))
                send({.action = Order,
                      .order = order,
                      .point = order == FormationOrder::Retreat
                                   ? glm::vec2{pos.x, pos.z} - glm::vec2{aim.x, aim.z} * 10.F
                                   : point,
                      .yaw = yaw});
        }
        if (ImGui::Button(text.face.c_str()))
            send({.action = Face, .yaw = yaw});
    }
    else if (command_page_ == 1) {
        for (int i = 0; i < 7; ++i) {
            if (i % 3)
                ImGui::SameLine();
            if (button(text.shapes[i], group && std::to_underlying(group->shape) == i,
                       command_width))
                send({.action = Shape, .shape = static_cast<FormationShape>(i)});
        }
    }
    else if (command_page_ == 3) {
        bool fire = group ? group->fire : true, kneel = group && group->kneel;
        if (ImGui::Checkbox(text.fire.c_str(), &fire))
            send({.action = Fire, .enabled = fire});
        bool lob = group && group->lob.value(), focus = group && group->focus.value();
        if (ImGui::Checkbox(text.lob.c_str(), &lob))
            send({.action = Lob, .enabled = lob});
        if (ImGui::Checkbox(text.focus.c_str(), &focus))
            send({.action = Focus, .enabled = focus});
        if (ImGui::Checkbox(text.kneel.c_str(), &kneel))
            send({.action = Kneel, .enabled = kneel});
    }
    else {
        float interval = group ? group->spacing : 1.35F;
        int width = group ? static_cast<int>(group->columns) : 0;
        if (ImGui::SliderFloat(text.interval.c_str(), &interval, .8F, 4.F, "%.2f m",
                               ImGuiSliderFlags_AlwaysClamp))
            send({.action = Spacing, .spacing = interval});
        if (ImGui::SliderInt(text.columns.c_str(), &width, 0, 32, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            send({.action = Width, .columns = unsigned(width)});
    }
    ImGui::Spacing();
    if (ImGui::Button(text.disband.c_str(), {-1, 0}))
        send({.action = Disband});
    ImGui::EndDisabled();
    ImGui::SeparatorText(text.roster.c_str());
    ImGui::TextUnformatted(format_text(text.selected, selected_soldiers_.size()).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!group_ || selected_soldiers_.empty());
    if (ImGui::Button(text.assign.c_str()))
        send({.action = Assign, .members = selected_soldiers_});
    ImGui::EndDisabled();
    if (ImGui::BeginChild("troops", {0, 145}, ImGuiChildFlags_Borders)) {
        for (auto id : party.members()) {
            if (!eligible(id))
                continue;
            ImGui::PushID(int(id.value));
            bool checked = std::ranges::contains(selected_soldiers_, id.value);
            auto const &actor = info.world.character(id);
            if (ImGui::Checkbox(names.character(actor).c_str(), &checked)) {
                if (checked)
                    selected_soldiers_.push_back(id.value);
                else
                    std::erase(selected_soldiers_, id.value);
            }
            if (group_ && group && std::ranges::contains(group->members, id.value)) {
                ImGui::SameLine(
                    std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - 150.F));
                bool captain = group->commander == id.value;
                if (ImGui::SmallButton((captain ? text.release : text.commander).c_str()))
                    send({.action = Commander, .target = captain ? 0 : id.value});
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (info.player_view.oblique())
        ImGui::TextWrapped("%s", text.drag.c_str());
    if (ImGui::Button(text.close.c_str()))
        commanding_ = false;
    bool const over_ui = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    ImGui::End();
    if (!info.player_view.oblique() || !mouse || over_ui || !commanding_) {
        line_start_.reset();
        selection_start_.reset();
        return;
    }
    auto *draw = ImGui::GetBackgroundDrawList();
    constexpr auto cyan = IM_COL32(93, 222, 246, 230);
    auto screen = [](glm::vec2 p) { return ImVec2{p.x, p.y}; };
    if (router.pressed(GameAction::SwingWeapon))
        selection_start_ = cursor;
    if (selection_start_) {
        auto const low = glm::min(*selection_start_, cursor),
                   high = glm::max(*selection_start_, cursor);
        draw->AddRectFilled(screen(low), screen(high), IM_COL32(60, 172, 205, 42));
        draw->AddRect(screen(low), screen(high), cyan);
        if (router.released(GameAction::SwingWeapon)) {
            selected_soldiers_.clear();
            for (auto id : party.members()) {
                if (!eligible(id))
                    continue;
                auto p = project(info.world.character(id).pose.position());
                if (p && glm::all(glm::greaterThanEqual(*p, low - 5.F)) &&
                    glm::all(glm::lessThanEqual(*p, high + 5.F)))
                    selected_soldiers_.push_back(id.value);
            }
            selection_start_.reset();
        }
    }
    for (auto id : party.members())
        if (std::ranges::contains(selected_soldiers_, id.value))
            if (auto p = project(info.world.character(id).pose.position()))
                draw->AddCircle(screen(*p), 7, cyan, 16, 2);
    if (router.pressed(GameAction::FillSoil))
        line_start_ = pick(cursor);
    if (!line_start_)
        return;
    auto const start = *line_start_;
    bool const released = router.released(GameAction::FillSoil);
    if (released)
        line_start_.reset();
    auto const end = pick(cursor);
    if (!end)
        return;
    auto const edge = *end - start;
    auto const length = glm::length(edge);
    bool const drag = length > .65F;
    Formation preview = group ? *group : Formation{};
    if (!group && group_)
        preview.members = selected_soldiers_;
    if (!group && !group_)
        for (auto id : party.members())
            if (eligible(id))
                preview.members.push_back(id.value);
    if (preview.members.empty())
        return;
    auto const goal = drag ? (start + *end) * .5F : start;
    float const facing = drag ? glm::degrees(std::atan2(-edge.y, edge.x)) : yaw;
    std::vector<Formation> previews =
        group_ || groups.empty() ? std::vector<Formation>{preview} : groups;
    float diameter = 0;
    for (auto const &unit : previews)
        for (auto id : unit.members)
            diameter =
                std::max(diameter, 2 * info.world.character(CharacterId{id}).pose.body.half_width);
    unsigned columns = 0;
    if (drag) {
        columns = unsigned(length / (preview.pitch(diameter) * previews.size())) + 1;
    }
    auto const centers = deployment_centers(previews, goal, facing, columns, diameter);
    for (std::size_t i = 0; i < previews.size(); ++i) {
        auto &unit = previews[i];
        unit.x = centers[i].x;
        unit.z = centers[i].y;
        unit.yaw = facing;
        unit.passage = 0;
        if (columns)
            unit.columns = columns;
        for (auto const &slot : formation_slots(unit, diameter)) {
            auto const p = slot.position;
            auto const y = continent.ground_height(p);
            if (!y)
                continue;
            auto pixel = project({p.x, *y + .1F, p.y});
            if (pixel) {
                draw->AddCircleFilled(screen(*pixel), 5, IM_COL32(91, 232, 203, 155));
                auto tip =
                    project({p.x + slot.facing.x * .55F, *y + .1F, p.y + slot.facing.y * .55F});
                if (tip)
                    draw->AddLine(screen(*pixel), screen(*tip), cyan, 2);
            }
        }
    }
    if (!released)
        return;
    if (!group && group_)
        send({.action = Assign, .members = selected_soldiers_});
    FormationRequest order{.action = Order,
                           .order = FormationOrder::Move,
                           .point = goal,
                           .yaw = facing,
                           .columns = columns};
    if (!drag) {
        float nearest = 18;
        for (auto const &other : info.world.characters) {
            if (other.dead || other.party_id == party.keyid())
                continue;
            auto p = project(other.pose.position() + glm::vec3{0, other.pose.body.height * .5F, 0});
            if (p && glm::distance(*p, cursor) < nearest) {
                nearest = glm::distance(*p, cursor);
                order.target = other.keyid;
                order.order =
                    group && group->focus.value() ? FormationOrder::Hold : FormationOrder::Charge;
            }
        }
    }
    send(order);
}
} // namespace lc1
