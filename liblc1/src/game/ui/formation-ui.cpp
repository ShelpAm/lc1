#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <glm/glm.hpp>
#include <imgui.h>
#include <limits>

namespace lc1 {
void GameUi::select_group(unsigned number, std::span<Formation const> groups)
{
    hold_start_.reset();
    picking_point_ = false;
    group_ = number;
    selection_.reset();
    selected_soldiers_.clear();
    for (auto const &g : groups)
        if (!number || number == g.number)
            selected_soldiers_.insert(selected_soldiers_.end(), g.members.begin(), g.members.end());
}

void GameUi::select_soldiers(Party const &party, std::vector<std::uint32_t> members)
{
    selected_soldiers_ = std::move(members);
    selection_ = party.selection(selected_soldiers_);
}

Formation const *GameUi::command_target(std::span<Formation const> groups) const
{
    if (selection_)
        return &*selection_;
    auto const current =
        std::ranges::find_if(groups, [&](auto const &g) { return !group_ || g.number == group_; });
    return current == groups.end() ? nullptr : &*current;
}

void GameUi::send_command(PlayerControls &controls, FormationRequest request) const
{
    if (selection_ && request.action != FormationAction::Assign) {
        if (selection_->members.empty())
            return;
        request.members = selection_->members;
    }
    else
        request.number = group_;
    controls.formation_orders.push_back(std::move(request));
}

std::vector<GameUi::CommandOption> GameUi::command_options(std::span<Formation const> groups,
                                                           glm::vec3 pos, glm::vec3 aim) const
{
    auto const *group = command_target(groups);
    using enum FormationAction;
    auto const &t = text_.formation;
    std::vector<CommandOption> out;
    auto add = [&](std::string label, FormationRequest request) {
        out.push_back({std::move(label), std::move(request)});
    };
    if (command_page_ == 0 || command_page_ == 2) {
        float yaw = glm::degrees(std::atan2(-aim.x, -aim.z));
        using enum FormationOrder;
        auto add_order = [&](FormationOrder order) {
            auto point = glm::vec2{pos.x, pos.z};
            if (order != Move)
                point += glm::vec2{aim.x, aim.z} * (order == Retreat ? -10.F : 10.F);
            add(t.orders[std::to_underlying(order)],
                {.action = Order, .order = order, .point = point, .yaw = yaw});
        };
        if (command_page_ == 0) {
            for (auto order : {Move, Follow, Charge, Hold, Retreat})
                add_order(order);
        }
        else {
            for (auto order : {Advance, Regroup, Engage, Drill})
                add_order(order);
            add(t.face, {.action = Face, .yaw = yaw});
            add(t.strict, {.action = Adherence, .adherence = FormationAdherence::Strict});
            add(t.flexible, {.action = Adherence, .adherence = FormationAdherence::Flexible});
        }
    }
    else if (command_page_ == 1) {
        using enum FormationShape;
        for (auto shape : {Column, Line, Loose, ShieldWall, Wedge, Square, Circle, Unformed})
            add(t.shapes[std::to_underlying(shape)], {.action = Shape, .shape = shape});
    }
    else if (command_page_ == 3) {
        add(t.fire, {.action = Fire, .enabled = true});
        add(t.cease, {.action = Fire, .enabled = false});
        add(t.lob, {.action = Lob, .enabled = !group || !group->lob.value()});
        add(t.focus, {.action = Focus, .enabled = !group || !group->focus.value()});
        add(t.kneel, {.action = Kneel, .enabled = !group || !group->kneel});
    }
    else {
        auto const options = (selection_ || group_) && group ? group->layout_options()
                                                             : common_layout_options(groups);
        for (auto option : options) {
            add(t.layout[std::to_underlying(option.command)],
                {.action = AdjustLayout, .adjustment = option.command});
            out.back().enabled = option.enabled;
        }
    }
    return out;
}

void GameUi::command_keys(GameInputRouter const &router, std::span<Formation const> groups,
                          glm::vec3 pos, glm::vec3 aim, PlayerControls &controls,
                          std::chrono::steady_clock::time_point now)
{
    bool const quick = router.held(GameAction::CommandMode);
    if (quick != quick_ || router.pressed(GameAction::ToggleCommandPanel) ||
        router.pressed(GameAction::CancelCommand)) {
        pointer_.reset();
        selection_start_.reset();
        line_start_.reset();
    }
    quick_ = quick;
    if (hold_start_ &&
        (router.pressed(GameAction::CancelCommand) ||
         router.pressed(GameAction::ToggleCommandPanel) ||
         (!router.held(GameAction::Order1) && !router.released(GameAction::Order1)))) {
        hold_start_.reset();
        picking_point_ = false;
        orders_open_ = false;
    }
    if (router.pressed(GameAction::CancelCommand)) {
        orders_open_ = false;
        details_ = false;
        return;
    }
    if (router.pressed(GameAction::ToggleCommandPanel))
        details_ = !details_;
    for (unsigned i = 0; i <= 9; ++i)
        if (router.pressed(static_cast<GameAction>(int(GameAction::Group0) + i))) {
            select_group(i, groups);
            orders_open_ = false;
            break;
        }
    for (int i = 0; i < 5; ++i)
        if (router.pressed(static_cast<GameAction>(int(GameAction::MovementOrders) + i))) {
            command_page_ = i;
            orders_open_ = true;
            return;
        }
    if (!orders_open_)
        return;
    if (command_page_ == 0 && router.pressed(GameAction::Order1))
        hold_start_ = now;
    bool const confirming = hold_start_.has_value();
    if (confirming) {
        picking_point_ = now - *hold_start_ >= std::chrono::milliseconds(300);
        if (!router.released(GameAction::Order1) || picking_point_)
            return;
        hold_start_.reset();
    }
    for (int i = 0; i <= int(GameAction::Order8) - int(GameAction::Order1); ++i)
        if ((i == 0 && command_page_ == 0)
                ? confirming
                : router.pressed(static_cast<GameAction>(int(GameAction::Order1) + i))) {
            if (group_ && !command_target(groups))
                return;
            auto options = command_options(groups, pos, aim);
            if (std::size_t(i) < options.size() && options[i].enabled) {
                send_command(controls, options[i].request);
                orders_open_ = false;
            }
            return;
        }
}

void GameUi::command_panel(GameUiContext const &info, Continent const &continent,
                           GameInputRouter const &router, glm::vec2 cursor,
                           PlayerControls &controls, bool mouse, glm::vec2 delta)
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
    auto send = [&](FormationRequest request) { send_command(controls, std::move(request)); };
    auto const pos = leader.pose.position();
    auto const aim = camera.heading();
    auto const yaw = glm::degrees(std::atan2(-aim.x, -aim.z));

    auto eligible = [&](CharacterId id) {
        return !info.world.character(id).dead && !info.world.controlled(id);
    };
    std::erase_if(selected_soldiers_, [&](auto id) {
        return !party.has_member(CharacterId{id}) || !eligible(CharacterId{id});
    });
    if (selection_)
        selection_ = party.selection(selected_soldiers_);
    auto const *group = command_target(groups);
    if (!details_) {
        ImGui::SetNextWindowPos({viewport.x * .5F, viewport.y - 44.F}, ImGuiCond_Always, {.5F, 1});
        ImGui::SetNextWindowSize({std::min(viewport.x * .9F, 850.F), 0});
        ImGui::Begin("###command_shortcuts", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
        auto const scope = selection_ ? format_text(text.selected, selected_soldiers_.size())
                           : group_   ? std::to_string(group_)
                                      : text.all;
        std::string line =
            std::format("{}   ·   {}   ·   Tab  {}   /   Esc", text.title, scope, text.roster);
        ImGui::TextUnformatted(line.c_str());
        if (quick_) {
            if (!selection_ && !selected_soldiers_.empty()) {
                ImGui::SameLine();
                ImGui::TextUnformatted(
                    format_text(text.selected, selected_soldiers_.size()).c_str());
            }
            ImGui::TextWrapped("%s", text.aim_attack.c_str());
        }
        if (group_ && !group)
            ImGui::TextWrapped("%s", text.empty.c_str());
        else {
            if (orders_open_) {
                int index = 1;
                for (auto const &option : command_options(groups, pos, aim)) {
                    auto label = std::format("F{} {}", index++, option.label);
                    auto const width = ImGui::CalcTextSize(label.c_str()).x;
                    if (index > 2 &&
                        ImGui::GetItemRectMax().x + 16.F + width <
                            ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
                        ImGui::SameLine(0, 16.F);
                    ImGui::BeginDisabled(!option.enabled);
                    ImGui::TextUnformatted(label.c_str());
                    ImGui::EndDisabled();
                }
            }
            else {
                std::string keys;
                for (auto const &tab : text.tabs)
                    keys += tab + "    ";
                ImGui::TextWrapped("%s", keys.c_str());
            }
        }
        ImGui::End();
    }
    else {
        ImGui::SetNextWindowSize(
            {std::min(485.F, viewport.x * .8F), std::min(565.F, viewport.y * .82F)},
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos({20, std::min(145.F, viewport.y * .12F)}, ImGuiCond_FirstUseEver);
        if (!ImGui::Begin((text.title + "###army").c_str(), &details_,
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
            if (!selection_ && i == group_)
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            bool const pressed =
                ImGui::Button((i ? std::to_string(i) : text.all).c_str(), {number_width, 0});
            if (!selection_ && i == group_)
                ImGui::PopStyleColor();
            if (pressed) {
                select_group(i, groups);
                group = command_target(groups);
            }
        }
        if (selection_)
            ImGui::TextUnformatted(format_text(text.selected, selected_soldiers_.size()).c_str());
        if (!group)
            ImGui::TextWrapped("%s", text.empty.c_str());
        for (auto const &g : groups) {
            if (selection_ || (group_ && group_ != g.number))
                continue;
            ImGui::TextUnformatted(format_text(text.stats, g.number, g.members.size(),
                                               100 * g.morale, 100 * g.training)
                                       .c_str());
            ImGui::TextDisabled("%s  /  %s", text.shapes[std::to_underlying(g.shape)].c_str(),
                                g.routing ? text.route.c_str()
                                          : text.orders[std::to_underlying(g.order)].c_str());
            ImGui::SameLine();
            ImGui::TextUnformatted(
                (g.adherence.value() == FormationAdherence::Strict ? text.strict : text.flexible)
                    .c_str());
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
            if (button(text.tabs[i], command_page_ == i, tab_width)) {
                command_page_ = i;
                orders_open_ = true;
            }
        }
        ImGui::Spacing();
        using enum FormationAction;
        ImGui::BeginDisabled((group_ && !group) || (selection_ && selected_soldiers_.empty()));
        auto const options = command_options(groups, pos, aim);
        for (auto const &[i, option] : std::views::enumerate(options)) {
            auto const &request = option.request;
            bool const active =
                group &&
                ((request.action == Order && request.order == group->order) ||
                 (request.action == Adherence && request.adherence == group->adherence.value()) ||
                 (request.action == Shape && request.shape == group->shape) ||
                 (request.action == Fire && request.enabled == group->fire) ||
                 (request.action == Lob && group->lob.value()) ||
                 (request.action == Focus && group->focus.value()) ||
                 (request.action == Kneel && group->kneel));
            auto label = orders_open_ ? std::format("F{} {}", i + 1, option.label) : option.label;
            if (i % 3)
                ImGui::SameLine();
            ImGui::PushID(int(i));
            ImGui::BeginDisabled(!option.enabled);
            if (button(label, active, command_width)) {
                send(request);
                orders_open_ = false;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", label.c_str());
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (command_page_ == 4 && (selection_ || group_) && group &&
            group->shape != FormationShape::Unformed) {
            float interval = group->spacing;
            if (ImGui::SliderFloat(text.interval.c_str(), &interval, .8F, 4.F, "%.2f m",
                                   ImGuiSliderFlags_AlwaysClamp))
                send({.action = Spacing, .spacing = interval});
            if (group->supports_width()) {
                int width = int(group->effective_width());
                ImGui::Text("%s  %u", text.ranks.c_str(), group->effective_depth());
                if (ImGui::SliderInt(text.columns.c_str(), &width, 1, int(group->members.size()),
                                     "%d", ImGuiSliderFlags_AlwaysClamp))
                    send({.action = Width, .columns = unsigned(width)});
            }
            else if (group->shape == FormationShape::Wedge) {
                ImGui::Text("%s  %d°    %s  %u", text.angle.c_str(), group->wedge_angle.value(),
                            text.thickness.c_str(), group->effective_depth());
            }
            else
                ImGui::Text("%s  %u", text.layers.c_str(), group->effective_depth());
        }
        ImGui::Spacing();
        if (!selection_ && ImGui::Button(text.disband.c_str(), {-1, 0}))
            send({.action = Disband});
        ImGui::EndDisabled();
        ImGui::SeparatorText(text.roster.c_str());
        ImGui::TextUnformatted(format_text(text.selected, selected_soldiers_.size()).c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(!group_ || selected_soldiers_.empty());
        auto const assign =
            selection_ && group_ ? std::format("{} {}", text.assign, group_) : text.assign;
        if (ImGui::Button(assign.c_str())) {
            send({.action = FormationAction::Assign, .members = selected_soldiers_});
            selection_.reset();
            group = command_target(groups);
        }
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
                    if (selection_)
                        selection_ = party.selection(selected_soldiers_);
                }
                if (!selection_ && group_ && group &&
                    std::ranges::contains(group->members, id.value)) {
                    ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
                                             ImGui::GetWindowContentRegionMax().x - 150.F));
                    bool captain = group->commander == id.value;
                    if (ImGui::SmallButton((captain ? text.release : text.commander).c_str()))
                        send({.action = Commander, .target = captain ? 0 : id.value});
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::TextWrapped("%s", text.drag.c_str());
        if (ImGui::Button(text.close.c_str()))
            details_ = false;
        ImGui::End();
    }
    if (picking_point_) {
        bool const released = router.released(GameAction::Order1);
        if (released) {
            hold_start_.reset();
            orders_open_ = picking_point_ = false;
        }
        if (!details_ && !info.player_view.oblique())
            cursor = viewport * .5F;
        auto const point = pick(cursor);
        if (!point || !mouse || (group_ && !group))
            return;
        auto *draw = ImGui::GetForegroundDrawList();
        ImVec2 const base{cursor.x, cursor.y};
        ImVec2 const top{cursor.x, cursor.y - 42};
        constexpr auto color = IM_COL32(91, 232, 203, 255);
        draw->AddCircle(base, 7, color, 20, 2);
        draw->AddLine(base, top, color, 3);
        draw->AddTriangleFilled(top, {top.x + 24, top.y + 8}, {top.x, top.y + 16}, color);
        if (released)
            send({.action = FormationAction::Order,
                  .order = FormationOrder::Move,
                  .point = *point,
                  .yaw = yaw});
        return;
    }
    if (!commanding()) {
        selection_start_.reset();
        line_start_.reset();
        return;
    }
    bool const over_ui = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
    if (!mouse || over_ui || viewport.x <= 0 || viewport.y <= 0) {
        line_start_.reset();
        selection_start_.reset();
        return;
    }
    if (!details_ && !info.player_view.oblique()) {
        if (!pointer_)
            pointer_ = viewport * glm::vec2{.5F, info.player_view.first_person() ? .5F : .35F};
        else
            *pointer_ = glm::clamp(*pointer_ + delta, glm::vec2{}, viewport);
        cursor = *pointer_;
    }
    else
        pointer_.reset();
    auto attack = [&](std::uint32_t id) {
        if (!group && group_) {
            if (selected_soldiers_.empty())
                return;
            send({.action = FormationAction::Assign, .members = selected_soldiers_});
        }
        send(
            {.action = FormationAction::Order,
             .order = group && group->focus.value() ? FormationOrder::Hold : FormationOrder::Charge,
             .yaw = yaw,
             .target = id});
    };
    CharacterSnapshot const *target = nullptr;
    if (!info.player_view.oblique() || router.pressed(GameAction::SelectSoldiers) ||
        router.released(GameAction::SelectSoldiers)) {
        auto const pixel = cursor;
        auto const ray = info.player_view.screen_ray(pixel, viewport);
        auto const origin = camera.position();
        float nearest = std::numeric_limits<float>::max();
        for (auto const &other : info.world.characters) {
            if (other.keyid == leader.keyid || other.dead)
                continue;
            auto const feet = other.pose.position();
            auto const &body = other.pose.body;
            auto const extent = glm::vec3{body.half_width, 0, body.half_width};
            auto const depth = glm::dot(feet - origin, ray);
            if (depth + body.height <= 0 || depth - body.height > nearest)
                continue;
            float const length = depth + body.height;
            auto hit = segment_box_fraction(origin, origin + ray * length, feet - extent,
                                            feet + extent + glm::vec3{0, body.height, 0});
            if (hit && *hit * length < nearest) {
                nearest = *hit * length;
                target = &other;
            }
        }
        if (target &&
            (info.world.relations.detained(target->keyid) ||
             WorldCollision{continent, info.world.trees, info.world.ore_nodes, &info.world.terrain}
                 .segment_blocked(origin, origin + nearest * ray, 0)))
            target = nullptr;
        auto *draw = ImGui::GetForegroundDrawList();
        auto const scale = ImGui::GetStyle().FontScaleMain;
        ImVec2 const center{pixel.x, pixel.y};
        constexpr auto shadow = IM_COL32(9, 12, 16, 235);
        constexpr auto amber = IM_COL32(255, 172, 48, 255);
        bool const friendly = target && target->party_id == party.keyid();
        auto const color = friendly ? IM_COL32(100, 239, 173, 255)
                           : target ? amber
                                    : IM_COL32(255, 255, 255, 250);
        auto stroke = [&](ImVec2 from, ImVec2 to) {
            draw->AddLine(from, to, shadow, 5 * scale);
            draw->AddLine(from, to, color, 2.5F * scale);
        };
        if (!details_ || target) {
            draw->AddCircleFilled(center, 4 * scale, shadow);
            draw->AddCircleFilled(center, 2.3F * scale, color);
            for (float sign : {-1.F, 1.F}) {
                stroke({pixel.x + sign * 7 * scale, pixel.y},
                       {pixel.x + sign * 17 * scale, pixel.y});
                stroke({pixel.x, pixel.y + sign * 7 * scale},
                       {pixel.x, pixel.y + sign * 17 * scale});
            }
        }
        if (target) {
            auto const feet = target->pose.position();
            auto const top = project(feet + glm::vec3{0, target->pose.body.height, 0});
            auto const bottom = project(feet);
            float right = pixel.x + 24 * scale;
            if (top && bottom) {
                auto const mid = (*top + *bottom) * .5F;
                float const h =
                    std::max(24 * scale, std::abs(bottom->y - top->y) * .5F + 6 * scale);
                float const w = std::max(20 * scale, h * .48F);
                right = mid.x + w + 12 * scale;
                for (float dx : {-1.F, 1.F})
                    for (float dy : {-1.F, 1.F}) {
                        ImVec2 corner{mid.x + dx * w, mid.y + dy * h};
                        stroke(corner, {corner.x - dx * 12 * scale, corner.y});
                        stroke(corner, {corner.x, corner.y - dy * 12 * scale});
                    }
            }
            auto const name = names.character(*target);
            auto const label = ImGui::CalcTextSize(name.c_str());
            auto const &action = friendly ? text.select_group : text.click_attack;
            auto const hint = ImGui::CalcTextSize(action.c_str());
            float const width = std::max(label.x, hint.x) + 24 * scale;
            float const height = label.y + hint.y + 18 * scale;
            float const x = std::max(0.F, std::min(right, viewport.x - width));
            float const y = std::max(0.F, std::min(pixel.y - height * .5F, viewport.y - height));
            draw->AddRectFilled({x, y}, {x + width, y + height}, shadow, 5 * scale);
            draw->AddRectFilled({x, y}, {x + 3 * scale, y + height}, color);
            draw->AddText({x + 12 * scale, y + 7 * scale}, IM_COL32_WHITE, name.c_str());
            draw->AddText({x + 12 * scale, y + 11 * scale + label.y}, color, action.c_str());
            if (router.pressed(GameAction::DeploySoldiers)) {
                if (!friendly)
                    attack(target->keyid);
                return;
            }
        }
    }
    if (!router.held(GameAction::SelectSoldiers) && !router.released(GameAction::SelectSoldiers))
        selection_start_.reset();
    if (!router.held(GameAction::DeploySoldiers) && !router.released(GameAction::DeploySoldiers))
        line_start_.reset();
    auto *draw = ImGui::GetBackgroundDrawList();
    constexpr auto cyan = IM_COL32(93, 222, 246, 230);
    auto screen = [](glm::vec2 p) { return ImVec2{p.x, p.y}; };
    if (router.pressed(GameAction::SelectSoldiers))
        selection_start_ = cursor;
    if (selection_start_) {
        auto const low = glm::min(*selection_start_, cursor),
                   high = glm::max(*selection_start_, cursor);
        draw->AddRectFilled(screen(low), screen(high), IM_COL32(60, 172, 205, 42));
        draw->AddRect(screen(low), screen(high), cyan);
        if (router.released(GameAction::SelectSoldiers)) {
            if (glm::length(high - low) < 5.F) {
                selection_start_.reset();
                if (target && target->party_id == party.keyid()) {
                    for (auto const &unit : groups)
                        if (std::ranges::contains(unit.members, target->keyid)) {
                            select_group(unit.number, groups);
                            return;
                        }
                    if (eligible(CharacterId{target->keyid}))
                        select_soldiers(party, {target->keyid});
                }
                return;
            }
            std::vector<std::uint32_t> selected;
            for (auto id : party.members()) {
                if (!eligible(id))
                    continue;
                auto p = project(info.world.character(id).pose.position());
                if (p && glm::all(glm::greaterThanEqual(*p, low - 5.F)) &&
                    glm::all(glm::lessThanEqual(*p, high + 5.F)))
                    selected.push_back(id.value);
            }
            select_soldiers(party, std::move(selected));
            group = command_target(groups);
            selection_start_.reset();
        }
    }
    for (auto id : party.members())
        if (std::ranges::contains(selected_soldiers_, id.value))
            if (auto p = project(info.world.character(id).pose.position()))
                draw->AddCircle(screen(*p), 7, cyan, 16, 2);
    if (router.pressed(GameAction::DeploySoldiers))
        line_start_ = pick(cursor);
    if (!line_start_)
        return;
    auto const start = *line_start_;
    bool const released = router.released(GameAction::DeploySoldiers);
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
        selection_ || group_ || groups.empty() ? std::vector<Formation>{preview} : groups;
    std::vector<float> diameters(previews.size());
    for (auto [unit, diameter] : std::views::zip(previews, diameters))
        for (auto id : unit.members)
            diameter =
                std::max(diameter, 2 * info.world.character(CharacterId{id}).pose.body.half_width);
    auto const diameter = std::ranges::max(diameters);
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
            unit.set_width(columns);
        for (auto const &slot : formation_slots(unit, diameters[i])) {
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
    if (!drag && info.player_view.oblique()) {
        std::uint32_t target = 0;
        float nearest = 18;
        for (auto const &other : info.world.characters) {
            if (other.dead || other.party_id == party.keyid())
                continue;
            auto p = project(other.pose.position() + glm::vec3{0, other.pose.body.height * .5F, 0});
            if (p && glm::distance(*p, cursor) < nearest) {
                nearest = glm::distance(*p, cursor);
                target = other.keyid;
            }
        }
        if (target) {
            attack(target);
            return;
        }
    }
    if (!group && group_)
        send({.action = FormationAction::Assign, .members = selected_soldiers_});
    send({.action = FormationAction::Order,
          .order = FormationOrder::Move,
          .point = goal,
          .yaw = facing,
          .columns = columns});
}
} // namespace lc1
