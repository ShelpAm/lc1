#include "lc1/game/ui/game-ui.hpp"

#include "lc1/error.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/resource.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/text/text-layout.hpp"
#include "lc1/text/utf8.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <imgui.h>
#include <ranges>
#include <rfl/enums.hpp>
#include <rfl/to_view.hpp>
#include <rfl/yaml.hpp>
#include <spdlog/spdlog.h>
#include <utility>

namespace lc1 {
namespace {
constexpr ImVec4 accent{0.83F, 0.69F, 0.43F, 1.0F};
constexpr float default_ui_scale = 1.3F;
constexpr float minimum_ui_scale = 1.0F;
constexpr float maximum_ui_scale = 2.0F;

struct UiSettingsFile {
    float ui_scale;
    std::optional<std::string> language;
};

void apply_ui_scale(float scale)
{
    // Rebuild from the unscaled defaults so changing the slider never accumulates rounding error.
    ImGuiStyle scaled_style{};
    std::ranges::copy(ImGui::GetStyle().Colors, scaled_style.Colors);
    scaled_style.ScaleAllSizes(scale);
    scaled_style.FontScaleMain = scale;
    ImGui::GetStyle() = scaled_style;
}

float ui_scale()
{
    return ImGui::GetStyle().FontScaleMain;
}

void panel_heading(char const *title)
{
    ImGui::TextColored(accent, "%s", title);
    ImGui::Separator();
    ImGui::Spacing();
}

void unavailable_button(char const *label, char const *reason)
{
    ImGui::BeginDisabled();
    ImGui::Button(label);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", reason);
}

template <class... Args> void show_text(std::string_view pattern, Args const &...args)
{
    ImGui::TextUnformatted(format_text(pattern, args...).c_str());
}

struct PanelText {
    CharacterText const &character;
    InventoryText const &inventory;
    DialogPresentation const &messages;
    std::string const &cancel;
};

CharacterSnapshot const *party_info(PanelText const &labels, GameUiContext const &info, ImVec2 size,
                                    std::optional<std::uint32_t> &party_id,
                                    std::optional<CharacterId> &character_id)
{
    auto const player_id = info.world.players.at(info.player_id).character_id;
    auto const *player = &info.world.character(player_id);
    auto const *selected = player;
    auto parties = info.world.parties | std::views::filter([player_id](Party const &party) {
                       return party.leader() == player_id || party.has_member(player_id);
                   });
    auto current = std::ranges::find_if(
        parties, [&](Party const &party) { return party_id == party.keyid(); });
    if (current == parties.end())
        current = parties.begin();
    Party const *party = current != parties.end() ? &*current : nullptr;
    std::vector<CharacterSnapshot const *> people;
    auto const resolve_selection = [&] {
        people.clear();
        if (party) {
            party_id = party->keyid();
            if (party->leader())
                people.push_back(&info.world.character(*party->leader()));
            for (auto id : party->members())
                people.push_back(&info.world.character(id));
            for (auto id : party->captives())
                people.push_back(&info.world.character(id));
        }
        auto chosen = std::ranges::find_if(
            people, [&](auto const *person) { return character_id == CharacterId{person->keyid}; });
        if (chosen != people.end())
            selected = *chosen;
        else if (std::ranges::find(people, player) != people.end())
            selected = player;
        else if (!people.empty())
            selected = people.front();
    };
    resolve_selection();
    if (ImGui::BeginChild("Party info", size, ImGuiChildFlags_Borders)) {
        panel_heading(labels.character.party.c_str());
        auto const preview = party ? format_text(labels.character.party_id, party->keyid())
                                   : labels.character.none.c_str();
        ImGui::SetNextItemWidth(-1.0F);
        if (ImGui::BeginCombo("##party", preview.c_str())) {
            for (auto const &candidate : parties) {
                auto const label = format_text(labels.character.party_id, candidate.keyid());
                if (ImGui::Selectable((label + "###" + std::to_string(candidate.keyid())).c_str(),
                                      &candidate == party)) {
                    party = &candidate;
                    character_id.reset();
                }
            }
            ImGui::EndCombo();
        }
        resolve_selection();
        if (ImGui::BeginChild("Members", {0, 0})) {
            float const row_height = std::max(25.0F, ImGui::GetFrameHeight());
            for (auto const *person : people) {
                ImGui::PushID(static_cast<int>(person->keyid));
                auto name = labels.messages.names().character(*person);
                if (person == player)
                    name += labels.character.me.c_str();
                if (party->has_captive(CharacterId{person->keyid}))
                    name += labels.character.captive.c_str();
                auto const *contract = party->contract(CharacterId{person->keyid});
                if (contract)
                    name += "\n" + format_text(labels.character.contract, contract->weekly_wage,
                                               contract->hours_remaining / 24, contract->arrears());
                if (ImGui::Selectable((name + "###member").c_str(), person == selected, 0,
                                      {0, contract ? 2 * row_height : row_height}))
                    selected = person;
                if (CharacterId{person->keyid} == party->leader()) {
                    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight());
                    ImGui::TextColored(accent, "★");
                }
                ImGui::PopID();
            }
            if (people.empty())
                ImGui::TextDisabled("%s", labels.character.empty.c_str());
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
    character_id = CharacterId{selected->keyid};
    return selected;
}

void character_details(PanelText const &labels, CharacterSnapshot const &person, ImVec2 size)
{
    if (ImGui::BeginChild("Details", size, ImGuiChildFlags_Borders)) {
        panel_heading(labels.character.details.c_str());
        auto const &config = person;
        ImGui::TextUnformatted(labels.messages.names().character(config).c_str());
        show_text(labels.character.age, config.age, config.level);
        ImGui::Spacing();
        ImGui::TextWrapped("%s", format_text(labels.character.faction,
                                             labels.character.faction_name(person.faction))
                                     .c_str());
        show_text(labels.character.membership, config.party_id);
        ImGui::Spacing();
        ImGui::TextDisabled("%s", labels.character.background.c_str());
        ImGui::TextWrapped("%s", labels.character.no_background.c_str());
    }
    ImGui::EndChild();
}

void character_stats(PanelText const &labels, WorldSnapshot const &world,
                     CharacterSnapshot const &person, ImVec2 size)
{
    if (ImGui::BeginChild("Attributes", size, ImGuiChildFlags_Borders)) {
        panel_heading(labels.character.attributes.c_str());
        float armor = 0;
        for (auto const &[type, id] : person.equipment)
            armor += world.definitions->equipments.at(id).property().armor;
        show_text(labels.character.health, person.health, person.max_health,
                  person.dead ? labels.character.dead.c_str() : "");
        show_text(labels.character.armor, armor);
        ImGui::TextUnformatted(labels.character.stats.c_str());
        ImGui::Spacing();
        auto const order = person.companion_order;
        show_text(labels.character.order,
                  order == CompanionOrder::Follow ? labels.character.follow.c_str()
                  : order == CompanionOrder::Wait ? labels.character.wait.c_str()
                                                  : labels.character.idle.c_str());
        ImGui::TextDisabled("%s", labels.character.unavailable.c_str());
    }
    ImGui::EndChild();
}

// Resolution-independent inventory artwork shared by rows, tooltips and detail cards.
void item_icon(game::ResourceDefinition const &resource, ImVec2 origin, float size)
{
    auto *draw = ImGui::GetWindowDrawList();
    auto const p = [=](float x, float y) {
        return ImVec2{origin.x + x * size, origin.y + y * size};
    };
    auto const line = [=](float x, float y, float x2, float y2, ImU32 color, float width = 0.035F) {
        draw->AddLine(p(x, y), p(x2, y2), color, size * width);
    };
    constexpr auto steel = IM_COL32(174, 192, 201, 255);
    constexpr auto edge = IM_COL32(223, 232, 227, 255);
    constexpr auto leather = IM_COL32(143, 92, 51, 255);
    constexpr auto gold = IM_COL32(221, 177, 85, 255);
    draw->AddRectFilled(origin, p(1, 1), IM_COL32(25, 31, 35, 255), size * 0.12F);
    switch (resource.keyid) {
    case 1:
        for (float y : {0.68F, 0.52F, 0.36F}) {
            draw->AddEllipseFilled(p(0.5F, y), {size * 0.29F, size * 0.14F}, gold);
            draw->AddEllipse(p(0.5F, y), {size * 0.23F, size * 0.09F}, IM_COL32(130, 88, 31, 255));
        }
        break;
    case 2:
        for (float y : {0.36F, 0.60F}) {
            line(0.25F, y + 0.1F, 0.7F, y - 0.05F, leather, 0.22F);
            draw->AddCircleFilled(p(0.25F, y + 0.1F), size * 0.11F, gold);
            draw->AddCircle(p(0.25F, y + 0.1F), size * 0.06F, leather);
        }
        break;
    case 3: {
        std::array points{p(0.17F, 0.65F), p(0.32F, 0.3F), p(0.74F, 0.25F), p(0.86F, 0.56F),
                          p(0.69F, 0.75F)};
        draw->AddConvexPolyFilled(points.data(), points.size(), steel);
        line(0.32F, 0.3F, 0.4F, 0.58F, edge);
        line(0.4F, 0.58F, 0.86F, 0.56F, edge);
        break;
    }
    case 4:
        draw->AddCircleFilled(p(0.5F, 0.46F), size * 0.29F, steel);
        draw->AddRectFilled(p(0.21F, 0.43F), p(0.79F, 0.78F), steel, size * 0.04F);
        line(0.29F, 0.51F, 0.71F, 0.51F, IM_COL32(30, 37, 42, 255), 0.08F);
        line(0.5F, 0.24F, 0.5F, 0.71F, edge, 0.05F);
        break;
    case 5: {
        std::array points{p(0.29F, 0.2F), p(0.43F, 0.28F), p(0.57F, 0.28F), p(0.71F, 0.2F),
                          p(0.8F, 0.43F), p(0.68F, 0.5F),  p(0.71F, 0.8F),  p(0.29F, 0.8F),
                          p(0.32F, 0.5F), p(0.2F, 0.43F)};
        draw->AddPolyline(points.data(), points.size(), steel, ImDrawFlags_Closed, size * 0.1F);
        draw->AddRectFilled(p(0.34F, 0.36F), p(0.66F, 0.77F), steel, size * 0.05F);
        line(0.5F, 0.35F, 0.5F, 0.73F, edge);
        break;
    }
    case 6:
        for (float x : {0.22F, 0.54F}) {
            draw->AddRectFilled(p(x, 0.22F), p(x + 0.18F, 0.7F), leather, size * 0.03F);
            draw->AddRectFilled(p(x, 0.61F), p(x + 0.27F, 0.8F), leather, size * 0.05F);
            line(x, 0.31F, x + 0.18F, 0.31F, gold);
        }
        break;
    case 9: {
        std::array points{p(.2F, .18F), p(.8F, .18F), p(.76F, .62F), p(.5F, .86F), p(.24F, .62F)};
        draw->AddConvexPolyFilled(points.data(), points.size(), steel);
        line(.5F, .2F, .5F, .78F, gold, .05F);
        line(.23F, .38F, .77F, .38F, gold, .05F);
        break;
    }
    case 1010:
        line(.15F, .85F, .74F, .26F, leather, .055F);
        draw->AddTriangleFilled(p(.89F, .11F), p(.57F, .28F), p(.72F, .43F), steel);
        break;
    case 1004:
        draw->PathArcTo(p(0.28F, 0.5F), size * 0.34F, -1.3F, 1.3F);
        draw->PathStroke(leather, 0, size * 0.055F);
        line(0.37F, 0.17F, 0.37F, 0.83F, edge, 0.018F);
        line(0.23F, 0.5F, 0.8F, 0.5F, steel, 0.02F);
        draw->AddTriangleFilled(p(0.86F, 0.5F), p(0.73F, 0.44F), p(0.73F, 0.56F), steel);
        break;
    case 1005:
        line(0.3F, 0.76F, 0.6F, 0.38F, steel, 0.18F);
        line(0.52F, 0.32F, 0.73F, 0.47F, gold, 0.16F);
        line(0.68F, 0.24F, 0.78F, 0.12F, gold, 0.025F);
        break;
    case 8:
        draw->AddTriangleFilled(p(0.12F, 0.76F), p(0.48F, 0.24F), p(0.88F, 0.76F), leather);
        break;
    case 1009:
        line(0.23F, 0.78F, 0.64F, 0.37F, leather, 0.07F);
        line(0.15F, 0.7F, 0.31F, 0.86F, steel, 0.06F);
        draw->AddQuadFilled(p(0.44F, 0.36F), p(0.71F, 0.12F), p(0.88F, 0.29F), p(0.64F, 0.56F),
                            steel);
        break;
    case 1006:
        line(0.37F, 0.84F, 0.58F, 0.38F, leather, 0.11F);
        draw->AddTriangleFilled(p(0.42F, 0.44F), p(0.65F, 0.1F), p(0.75F, 0.47F),
                                IM_COL32(239, 103, 35, 255));
        draw->AddTriangleFilled(p(0.49F, 0.46F), p(0.62F, 0.26F), p(0.68F, 0.48F),
                                IM_COL32(255, 216, 106, 255));
        break;
    default:
        line(0.31F, 0.73F, 0.74F, 0.23F, steel, 0.09F);
        draw->AddTriangleFilled(p(0.7F, 0.24F), p(0.8F, 0.16F), p(0.77F, 0.3F), edge);
        line(0.27F, 0.59F, 0.48F, 0.76F, gold, 0.06F);
        line(0.21F, 0.86F, 0.33F, 0.72F, leather, 0.07F);
        break;
    }
}

void item_summary(PanelText const &labels, game::ResourceDefinition const &resource,
                  std::uint32_t quantity)
{
    auto const origin = ImGui::GetCursorScreenPos();
    float const available = ImGui::GetContentRegionAvail().x;
    bool const side_by_side = available >= 230.0F;
    float const size = std::min(96.0F, available);
    item_icon(resource, origin, size);
    ImGui::Dummy({size, size});
    if (side_by_side)
        ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextWrapped("%s", labels.messages.item_name(resource.keyid).c_str());
    show_text(labels.inventory.count, quantity);
    show_text(labels.inventory.each, resource.weight / 1000.0);
    show_text(labels.inventory.stack, quantity * (resource.weight / 1000.0));
    ImGui::EndGroup();
}

std::vector<game::ResourceStack> inventory_items(game::Bag const &bag, int category,
                                                 std::vector<std::uint32_t> const &order)
{
    std::vector<game::ResourceStack> items;
    for (auto const &[keyid, quantity] : bag.quantities()) {
        auto const *resource = game::find_resource(keyid);
        bool const equipment = resource->category == game::ResourceCategory::Equipment;
        if (category == 0 || (category == 1 && equipment) || (category == 2 && !equipment))
            items.push_back({keyid, quantity});
    }
    std::ranges::sort(items, [&](auto const &left, auto const &right) {
        auto const l = std::ranges::find(order, left.keyid);
        auto const r = std::ranges::find(order, right.keyid);
        if (l != r && (l != order.end() || r != order.end()))
            return l < r;
        auto const *a = game::find_resource(left.keyid);
        auto const *b = game::find_resource(right.keyid);
        if (a->category != b->category)
            return a->category < b->category;
        if (a->weight != b->weight)
            return a->weight < b->weight;
        return left.keyid < right.keyid;
    });
    return items;
}

game::ResourceDefinition const *
inventory_panel(PanelText const &labels, CharacterSnapshot const &person, ImVec2 size,
                int &category, std::optional<std::uint32_t> &resource_id,
                std::vector<std::uint32_t> &order, std::array<char, 64> &search, bool can_discard,
                std::optional<DropRequest> &pending_drop, std::optional<DropRequest> &drop)
{
    bool open_discard = false;
    auto const &bag = person.bag;
    auto const *selected =
        resource_id && bag.quantity_of(*resource_id) ? game::find_resource(*resource_id) : nullptr;
    if (ImGui::BeginChild("Inventory panel", size, ImGuiChildFlags_Borders)) {
        panel_heading(labels.inventory.title.c_str());
        auto const used = bag.total_weight();
        auto const capacity = bag.max_weight();
        auto const weight = std::format("{:.2f} / {:.2f} kg", used / 1000.0, capacity / 1000.0);
        ImGui::ProgressBar(capacity ? static_cast<float>(used) / capacity : 0.0F, {-1, 0},
                           weight.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", labels.inventory.capacity.c_str());
        std::array const names{labels.inventory.all + "###all",
                               labels.inventory.equipment + "###equipment",
                               labels.inventory.items + "###items"};
        float const tab_height = std::max(26.0F, ImGui::GetFrameHeight());
        for (int i = 0; i < static_cast<int>(names.size()); ++i) {
            if (i)
                ImGui::SameLine();
            if (ImGui::Selectable(
                    names[i].c_str(), category == i, 0,
                    {std::max(1.0F, (size.x - 56.0F * ui_scale()) / 3), tab_height})) {
                category = i;
                selected = nullptr;
                order.clear();
            }
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##inventory-search", labels.inventory.search.c_str(),
                                 search.data(), search.size());
        auto items = inventory_items(bag, category, order);
        if (search[0]) {
            std::string_view const query{search.data()};
            std::erase_if(items, [&](auto const &item) {
                auto const &name = labels.messages.item_name(item.keyid);
                return std::search(name.begin(), name.end(), query.begin(), query.end(),
                                   [](unsigned char a, unsigned char b) {
                                       return std::tolower(a) == std::tolower(b);
                                   }) == name.end();
            });
        }
        float const footer = ImGui::GetFrameHeightWithSpacing();
        if (ImGui::BeginChild("Items", {0, -footer}, ImGuiChildFlags_None,
                              ImGuiWindowFlags_AlwaysVerticalScrollbar)) {
            float const scale = ui_scale();
            float const icon_size = 34.0F * scale;
            float const icon_margin = 5.0F * scale;
            float const text_offset = 48.0F * scale;
            float const text_margin = 5.0F * scale;
            float const row_height =
                std::max({54.0F * scale, icon_size + icon_margin * 2.0F,
                          text_margin * 2.0F + ImGui::GetTextLineHeight() * 2.0F});
            for (auto const &item : items) {
                auto const *resource = game::find_resource(item.keyid);
                ImGui::PushID(static_cast<int>(item.keyid));
                auto const position = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##item", selected == resource, 0, {0, row_height}))
                    selected = resource;
                if (ImGui::BeginDragDropSource()) {
                    ImGui::SetDragDropPayload("INVENTORY_ORDER", &item.keyid, sizeof(item.keyid));
                    ImGui::TextUnformatted(labels.messages.item_name(resource->keyid).c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (auto const *payload = ImGui::AcceptDragDropPayload("INVENTORY_ORDER")) {
                        auto const source = *static_cast<std::uint32_t const *>(payload->Data);
                        if (source != item.keyid &&
                            std::ranges::find(items, source, &game::ResourceStack::keyid) !=
                                items.end()) {
                            order.clear();
                            for (auto const &entry : items)
                                if (entry.keyid != source) {
                                    if (entry.keyid == item.keyid)
                                        order.push_back(source);
                                    order.push_back(entry.keyid);
                                }
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                bool show_details = false;
                if (ImGui::BeginPopupContextItem("Item actions")) {
                    show_details = ImGui::MenuItem(
                        (labels.inventory.details + "###inventory_details").c_str());
                    if (ImGui::MenuItem((labels.inventory.discard + "###inventory_discard").c_str(),
                                        nullptr, false, can_discard)) {
                        DropRequest request{CharacterId{person.keyid}, {item.keyid, 1}};
                        if (item.quantity == 1)
                            drop = request;
                        else {
                            pending_drop = request;
                            open_discard = true;
                        }
                    }
                    ImGui::EndPopup();
                }
                if (show_details)
                    ImGui::OpenPopup("Item details");
                if (ImGui::BeginPopup("Item details")) {
                    item_summary(labels, *resource, item.quantity);
                    ImGui::EndPopup();
                }
                auto *draw = ImGui::GetWindowDrawList();
                item_icon(*resource, {position.x + icon_margin, position.y + icon_margin},
                          icon_size);
                if (ImGui::IsItemHovered() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                    ImGui::BeginTooltip();
                    item_summary(labels, *resource, item.quantity);
                    ImGui::EndTooltip();
                }
                draw->AddText({position.x + text_offset, position.y + text_margin},
                              ImGui::GetColorU32(ImGuiCol_Text),
                              labels.messages.item_name(resource->keyid).c_str());
                auto const detail = std::format("x{}   {:.2f} kg", item.quantity,
                                                item.quantity * (resource->weight / 1000.0));
                draw->AddText({position.x + text_offset,
                               position.y + text_margin + ImGui::GetTextLineHeight()},
                              ImGui::GetColorU32(ImGuiCol_Text), detail.c_str());
                ImGui::PopID();
            }
            if (items.empty())
                ImGui::TextWrapped("%s", labels.inventory.empty.c_str());
        }
        ImGui::EndChild();
        unavailable_button((labels.inventory.transfer + "###inventory_transfer").c_str(),
                           labels.inventory.no_transfer.c_str());
        if (open_discard)
            ImGui::OpenPopup(
                (labels.inventory.discard_title + "###inventory_discard_title").c_str());
        if (ImGui::BeginPopupModal(
                (labels.inventory.discard_title + "###inventory_discard_title").c_str(), nullptr,
                ImGuiWindowFlags_AlwaysAutoResize)) {
            if (!pending_drop || !can_discard || pending_drop->character.value != person.keyid ||
                bag.quantity_of(pending_drop->stack.keyid) == 0) {
                pending_drop.reset();
                ImGui::CloseCurrentPopup();
            }
            else {
                auto &stack = pending_drop->stack;
                auto const held = bag.quantity_of(stack.keyid);
                constexpr std::uint32_t minimum = 1;
                stack.quantity = std::min(stack.quantity, held);
                ImGui::TextUnformatted(labels.messages.item_name(stack.keyid).c_str());
                ImGui::SliderScalar((labels.inventory.quantity + "###inventory_quantity").c_str(),
                                    ImGuiDataType_U32, &stack.quantity, &minimum, &held, "%u",
                                    ImGuiSliderFlags_AlwaysClamp);
                if (ImGui::Button((labels.inventory.discard + "###inventory_discard").c_str())) {
                    drop = pending_drop;
                    pending_drop.reset();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button((labels.cancel + "###cancel").c_str())) {
                    pending_drop.reset();
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    resource_id = selected ? std::optional{selected->keyid} : std::nullopt;
    return selected;
}

bool draw_character_preview(PanelText const &labels, CharacterSnapshot const &person,
                            game::ResourceDefinition const *item, bool &preview_item, ImVec2 size,
                            std::uint64_t texture, float &yaw, float &zoom)
{
    bool visible = ImGui::BeginChild("Character preview", size, ImGuiChildFlags_Borders);
    if (visible) {
        if (ImGui::RadioButton((labels.inventory.character + "###inventory_character").c_str(),
                               !preview_item))
            preview_item = false;
        ImGui::SameLine();
        ImGui::BeginDisabled(!item);
        if (ImGui::RadioButton((labels.inventory.item + "###inventory_item").c_str(), preview_item))
            preview_item = true;
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::TextUnformatted(preview_item && item
                                   ? labels.messages.item_name(item->keyid).c_str()
                                   : labels.messages.names().character(person).c_str());
        auto const available = ImGui::GetContentRegionAvail();
        float const height =
            std::min(std::max(1.0F, available.y - ImGui::GetFrameHeightWithSpacing()),
                     available.x * (768.0F / 512.0F));
        float const width = height * (512.0F / 768.0F);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (available.x - width) * 0.5F);
        auto const image_origin = ImGui::GetCursorScreenPos();
        if (texture)
            ImGui::Image(texture, {width, height});
        ImGui::SetCursorScreenPos(image_origin);
        ImGui::InvisibleButton("Rotate character", {width, height});
        if (ImGui::IsItemHovered()) {
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                yaw = std::remainder(yaw + ImGui::GetIO().MouseDelta.x * 0.6F, 360.0F);
            zoom = std::clamp(zoom + ImGui::GetIO().MouseWheel * 0.08F, 0.7F, 1.5F);
        }
        if (ImGui::Button((labels.inventory.reset + "###inventory_reset").c_str())) {
            yaw = -20;
            zoom = 1;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", labels.inventory.rotate.c_str());
    }
    ImGui::EndChild();
    return visible;
}

void equipment_details(PanelText const &labels, CharacterSnapshot const &person, ImVec2 size,
                       game::ResourceDefinition const *resource, int &slot, float &slot_position,
                       float &slot_target, GameUiContext const &info, GameUiActions &actions)
{
    auto const armor = resource ? info.world.definitions->equipments.find(resource->keyid)
                                : info.world.definitions->equipments.end();
    auto const weapon = resource ? info.world.definitions->weapons.find(resource->keyid)
                                 : info.world.definitions->weapons.end();
    if (ImGui::BeginChild("Equipment details", size, ImGuiChildFlags_Borders)) {
        float const scale = ui_scale();
        panel_heading(labels.inventory.gear.c_str());
        float const gap = ImGui::GetStyle().ItemSpacing.x;
        float const slots_width = 86.0F * scale;
        float const cards_width =
            std::max(100.0F, ImGui::GetContentRegionAvail().x - slots_width - gap);
        float const content_height =
            std::max(160.0F * scale,
                     ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2);
        std::array const slot_names{labels.inventory.head.c_str(), labels.inventory.body.c_str(),
                                    labels.inventory.feet.c_str(),
                                    labels.messages.item_name(game::shield.keyid).c_str(),
                                    labels.inventory.hand.c_str()};
        float const slot_height = 58.0F * scale;
        // Draw slots first so a click updates both detail cards in the same frame.
        auto const start = ImGui::GetCursorPos();
        ImGui::SetCursorPosX(start.x + cards_width + gap);
        if (ImGui::BeginChild("Slots", {slots_width, content_height})) {
            ImGui::TextDisabled("%s", labels.inventory.slots.c_str());
            // Keep positions unwrapped so crossing Head/Ranged follows the same short slide.
            slot_position += (slot_target - slot_position) *
                             (1.0F - std::exp(-14.0F * ImGui::GetIO().DeltaTime));
            if (std::abs(slot_target - slot_position) < 0.001F)
                slot_position = slot_target;
            float const step = slot_height + ImGui::GetStyle().ItemSpacing.y;
            if (ImGui::BeginChild("Slot wheel", {0, step * 3}, ImGuiChildFlags_None,
                                  ImGuiWindowFlags_NoScrollbar |
                                      ImGuiWindowFlags_NoScrollWithMouse)) {
                auto const origin = ImGui::GetCursorPos();
                int const center = static_cast<int>(std::floor(slot_position));
                int const count = static_cast<int>(slot_names.size());
                for (int position = center - 2; position <= center + 3; ++position) {
                    int const i = (position % count + count) % count;
                    float const y = origin.y + (position - slot_position + 1) * step;
                    if (y + slot_height <= origin.y || y >= origin.y + step * 3)
                        continue;
                    ImGui::SetCursorPos({origin.x, y});
                    ImGui::PushID(position);
                    if (ImGui::Selectable((std::string{slot_names[i]} + "###slot").c_str(),
                                          slot == i, 0, {0, slot_height})) {
                        slot = i;
                        slot_target = static_cast<float>(position);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
        ImGui::SetCursorPos(start);
        constexpr std::array types{EquipmentType::Head, EquipmentType::Body, EquipmentType::Foot,
                                   EquipmentType::Shield};
        auto const worn_armor = [&](EquipmentType type) -> game::ResourceDefinition const * {
            auto const found = person.equipment.find(type);
            return found == person.equipment.end() ? nullptr : game::find_resource(found->second);
        };
        auto const *main_hand = person.main_hand ? game::find_resource(*person.main_hand) : nullptr;
        game::ResourceDefinition const *current = nullptr;
        if (slot == 4)
            current = main_hand;
        else if (slot >= 0 && slot < 4)
            current = worn_armor(types[slot]);
        if (ImGui::BeginChild("Item cards", {cards_width, content_height})) {
            float const card_height =
                std::max(70.0F * scale, (ImGui::GetContentRegionAvail().y - gap) * 0.5F);
            if (current) {
                if (ImGui::BeginChild("Equipped item", {0, card_height}, ImGuiChildFlags_Borders)) {
                    ImGui::TextColored(
                        accent, "%s",
                        format_text(labels.inventory.current, slot_names[slot]).c_str());
                    ImGui::TextUnformatted(labels.messages.item_name(current->keyid).c_str());
                    if (slot < 4) {
                        show_text(
                            labels.character.armor,
                            info.world.definitions->equipments.at(current->keyid).property().armor);
                    }
                    else {
                        auto const &equipped = info.world.definitions->weapons.at(current->keyid);
                        if (equipped.action() == WeaponAction::Torch)
                            ImGui::TextUnformatted(person.dead
                                                       ? labels.inventory.extinguished.c_str()
                                                       : labels.inventory.burning.c_str());
                        else if (equipped.action() == WeaponAction::ToggleLight)
                            ImGui::TextUnformatted(person.flashlight_on
                                                       ? labels.inventory.light_on.c_str()
                                                       : labels.inventory.light_off.c_str());
                        else {
                            show_text(labels.inventory.attack, equipped.property().attack);
                            show_text(labels.inventory.range, equipped.property().range);
                        }
                    }
                }
                ImGui::EndChild();
            }
            if (resource) {
                if (ImGui::BeginChild("Selected equipment", {0, 0}, ImGuiChildFlags_Borders)) {
                    ImGui::TextColored(accent, "%s", labels.inventory.selected.c_str());
                    item_summary(labels, *resource, person.bag.quantity_of(resource->keyid));
                    if (resource->keyid == game::wood.keyid)
                        ImGui::TextWrapped("%s", labels.inventory.wood.c_str());
                    else if (resource->keyid == game::pig_iron.keyid)
                        ImGui::TextWrapped("%s", labels.inventory.pig_iron.c_str());
                    else if (resource->keyid == game::moneta.keyid)
                        ImGui::TextWrapped("%s", labels.inventory.moneta.c_str());
                    if (armor != info.world.definitions->equipments.end()) {
                        show_text(labels.inventory.slot,
                                  slot_names[std::to_underlying(armor->second.type())]);
                        show_text(labels.character.armor, armor->second.property().armor);
                    }
                    if (weapon != info.world.definitions->weapons.end()) {
                        show_text(labels.inventory.slot, slot_names[4]);
                        if (weapon->second.action() == WeaponAction::DigTerrain)
                            ImGui::TextWrapped("%s", labels.inventory.dig.c_str());
                        else if (weapon->second.action() == WeaponAction::ToggleLight)
                            ImGui::TextUnformatted(labels.inventory.toggle.c_str());
                        else if (weapon->second.action() == WeaponAction::Torch)
                            ImGui::TextWrapped("%s", labels.inventory.torch.c_str());
                        else {
                            show_text(labels.inventory.attack, weapon->second.property().attack);
                            show_text(labels.inventory.range, weapon->second.property().range);
                        }
                    }
                }
                ImGui::EndChild();
            }
        }
        ImGui::EndChild();
        bool const controllable = info.world.can_manage_equipment(info.player_id, person);
        if (controllable && resource && resource->keyid == game::wood.keyid &&
            ImGui::Button(labels.inventory.fletch.c_str()))
            actions.equipment = EquipmentRequest{CharacterId{person.keyid}, resource->keyid, true,
                                                 EquipmentRequest::Supply::Fletch};
        if (controllable && person.keyid != info.world.player(info.player_id).keyid) {
            auto const &player = info.world.player(info.player_id);
            auto const ammo = player.ammo;
            if (ammo &&
                ImGui::Button(
                    (labels.inventory.supply + " " + labels.messages.item_name(ammo)).c_str()))
                actions.equipment = EquipmentRequest{CharacterId{person.keyid}, ammo, true,
                                                     EquipmentRequest::Supply::Transfer};
        }
        bool const ammo = resource && game::ammunition(resource->keyid);
        bool const wearable = armor != info.world.definitions->equipments.end() ||
                              weapon != info.world.definitions->weapons.end();
        auto const *replaced = armor != info.world.definitions->equipments.end()
                                   ? worn_armor(armor->second.type())
                                   : main_hand;
        bool const can_equip =
            controllable && (ammo || (wearable && person.bag.can_exchange(resource, replaced)));
        ImGui::BeginDisabled(!can_equip);
        if (ImGui::Button((labels.inventory.equip + "###inventory_equip").c_str()))
            actions.equipment = EquipmentRequest{CharacterId{person.keyid}, resource->keyid, true};
        ImGui::EndDisabled();
        if (controllable && wearable && !can_equip &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", labels.inventory.no_room.c_str());
        ImGui::SameLine();
        bool const can_unequip =
            controllable && current && person.bag.can_exchange(nullptr, current);
        ImGui::BeginDisabled(!can_unequip);
        if (ImGui::Button((labels.inventory.unequip + "###inventory_unequip").c_str()))
            actions.equipment = EquipmentRequest{CharacterId{person.keyid}, current->keyid, false};
        ImGui::EndDisabled();
        if (controllable && current && !can_unequip &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", labels.inventory.full.c_str());
        ImGui::SameLine();
        unavailable_button((labels.inventory.save + "###inventory_save").c_str(),
                           labels.inventory.no_presets.c_str());
        unavailable_button((labels.inventory.apply + "###inventory_apply").c_str(),
                           labels.inventory.no_presets.c_str());
    }
    ImGui::EndChild();
}

// Layer-based volumetric cloud controls. Values are clamped to what the renderer
// validates at registration: an out-of-range edit must not turn into a fatal error on
// the next frame.
void clouds(lc1::CloudSettings *settings, DebugText const &debug_text)
{
    if (settings == nullptr)
        return;
    auto &clouds = *settings;
    if (!ImGui::CollapsingHeader((debug_text.clouds + "###debug_clouds").c_str()))
        return;
    ImGui::Checkbox((debug_text.enabled + "###debug_enabled").c_str(), &clouds.enabled);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.coverage + "###debug_coverage").c_str(), &clouds.coverage, 0.02F,
                       1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.density + "###debug_density").c_str(), &clouds.density, 0.0F,
                       3.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.brightness + "###debug_brightness").c_str(),
                       &clouds.radiance_scale, 0.5F, 8.0F, "x%.1f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.bottom + "###debug_bottom").c_str(), &clouds.bottom, 10.0F,
                       7900.0F, "%.0f m",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.top + "###debug_top").c_str(), &clouds.top, 110.0F, 8000.0F,
                       "%.0f m", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    // The renderer requires a layer with thickness; keep the two fields ordered here
    // instead of letting the next registration fail.
    clouds.top = std::max(clouds.top, clouds.bottom + 100.0F);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.shape + "###debug_shape").c_str(), &clouds.noise_scale, 100.0F,
                       120000.0F, "%.0f m",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.detail + "###debug_detail").c_str(), &clouds.detail_strength,
                       0.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.extinction + "###debug_extinction").c_str(), &clouds.extinction,
                       0.002F, 0.3F, "%.3f /m",
                       ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat((debug_text.anisotropy + "###debug_anisotropy").c_str(), &clouds.anisotropy,
                       -0.9F, 0.9F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    ImGui::SliderFloat3((debug_text.wind + "###debug_wind").c_str(), &clouds.wind_velocity.x,
                        -40.0F, 40.0F, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    std::array<char const *, 5> const debug_names{
        debug_text.off.c_str(), debug_text.density.c_str(), debug_text.sun.c_str(),
        debug_text.view.c_str(), debug_text.steps.c_str()};
    int debug = static_cast<int>(clouds.debug);
    ImGui::SetNextItemWidth(180.0F * ui_scale());
    if (ImGui::Combo((debug_text.mode + "###debug_mode").c_str(), &debug, debug_names.data(),
                     static_cast<int>(debug_names.size())))
        clouds.debug = static_cast<lc1::CloudSettings::Debug>(debug);
}

} // namespace

GameUi::GameUi(Language language, Translations text) : language_(language), text_(std::move(text))
{
}

GameUi::GameUi(std::filesystem::path settings_file, bool local_host)
    : settings_file_(std::move(settings_file)), local_host_(local_host)
{
    auto language = Language::English;
    auto stream = std::ifstream{settings_file_};
    if (stream) {
        auto settings = rfl::yaml::read<UiSettingsFile>(stream);
        if (!settings) {
            spdlog::warn("[ui] cannot read {}: {}", settings_file_.string(),
                         settings.error().what());
        }
        else {
            if (std::isfinite(settings->ui_scale))
                ui_scale_ = std::clamp(settings->ui_scale, minimum_ui_scale, maximum_ui_scale);
            else
                spdlog::warn("[ui] ignoring non-finite scale in {}", settings_file_.string());
            if (settings->language == "zh-CN")
                language = Language::SimplifiedChinese;
            else if (settings->language && *settings->language != "en-US")
                spdlog::warn("[ui] unknown language {}", *settings->language);
        }
    }
    else
        persist_settings();
    load_language(language);
}

namespace {
std::optional<Translations> read_ui(Language language)
{
    auto const path = locale_path(language) / "ui.yaml";
    std::ifstream stream{path};
    if (!stream)
        return std::nullopt;
    auto result = rfl::yaml::read<Translations, rfl::NoOptionals>(stream);
    if (!result) {
        spdlog::warn("[ui] invalid {}: {}", path.string(), result.error().what());
        return std::nullopt;
    }
    if (result->map.places.size() != rfl::get_enumerator_array<LocationType>().size()) {
        spdlog::warn("[ui] incomplete map legend in {}", path.string());
        return std::nullopt;
    }
    return std::move(*result);
}
} // namespace

std::u32string hud_codepoints()
{
    std::u32string result;
    auto const append = [&](auto field) {
        auto const &value = *field.value();
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::same_as<T, std::string>)
            result += text::decode_utf8(value);
        else if constexpr (std::same_as<T, decltype(HudText::places)>) {
            for (auto const &[key, name] : value)
                result += text::decode_utf8(name);
        }
        else
            for (auto const &label : value)
                result += text::decode_utf8(label);
    };
    for (auto language : {Language::English, Language::SimplifiedChinese}) {
        if (auto ui = read_ui(language)) {
            rfl::to_view(ui->hud).apply(append);
            rfl::to_view(ui->construction).apply(append);
            rfl::to_view(ui->guide).apply(append);
            rfl::to_view(ui->formation).apply(append);
            rfl::to_view(ui->save).apply(append);
        }
    }
    return result;
}

void GameUi::load_language(Language language)
{
    if (auto ui = read_ui(language)) {
        text_ = std::move(*ui);
        language_ = language;
        return;
    }
    auto const path = locale_path(language) / "ui.yaml";
    if (language == Language::English)
        throw Error("cannot load default translations {}", path.string());
    spdlog::warn("[ui] cannot load {}, using English", path.string());
    load_language(Language::English);
}

void GameUi::set_language(Language language)
{
    load_language(language);
    persist_settings();
}

void GameUi::persist_settings() const
{
    if (settings_file_.empty())
        return;

    std::error_code error;
    auto const parent = settings_file_.parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent, error);
    if (error) {
        spdlog::warn("[ui] cannot create {}: {}", parent.string(), error.message());
        return;
    }

    auto stream = std::ofstream{settings_file_, std::ios::binary | std::ios::trunc};
    if (!stream) {
        spdlog::warn("[ui] cannot write {}", settings_file_.string());
        return;
    }
    rfl::yaml::write(UiSettingsFile{.ui_scale = ui_scale_,
                                    .language = language_ == Language::English ? "en-US" : "zh-CN"},
                     stream);
    if (!stream)
        spdlog::warn("[ui] failed while writing {}", settings_file_.string());
}

void GameUi::open_save(std::string_view name)
{
    save_name_.fill('\0');
    std::ranges::copy(name.substr(0, save_name_.size() - 1), save_name_.begin());
    save_open_ = true;
    load_open_ = false;
}

void GameUi::toggle_menu()
{
    if (save_open_ || load_open_) {
        save_open_ = false;
        load_open_ = false;
        return;
    }
    if (state_ == State::InGame) {
        player_info_opened_ = false;
        state_ = State::MainMenu;
    }
    else {
        state_ = State::InGame;
    }
}

GameUiActions GameUi::choose_character(WorldSnapshot const &world, WorldNames const &names,
                                       std::optional<CharacterId> pending)
{
    apply_ui_scale(ui_scale_);
    GameUiActions actions;
    auto const &menu = text_.menu;
    auto const size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({size.x * .5F, size.y * .5F}, ImGuiCond_Always, {.5F, .5F});
    ImGui::SetNextWindowSize(
        {std::min(620.F * ui_scale_, size.x * .94F), std::min(540.F * ui_scale_, size.y * .9F)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20.F * ui_scale_, 16.F * ui_scale_});
    ImGui::Begin("###choose_character", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    ImGui::TextColored(accent, "%s", menu.choose_character.c_str());
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-1);
    bool const changed =
        ImGui::InputTextWithHint("##character_search", menu.find_character.c_str(),
                                 character_search_.data(), character_search_.size());
    std::string_view query = character_search_.data();
    std::vector<std::size_t> matches;
    if (!query.empty()) {
        for (std::size_t i = 0; i < world.character_count(); ++i) {
            auto const &c = world.character_at(i);
            if (names.character(c).contains(query) || std::to_string(c.keyid).contains(query))
                matches.push_back(i);
        }
    }
    auto const rows = query.empty() ? world.character_count() : matches.size();
    auto const height =
        ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 8 * ui_scale_;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {6 * ui_scale_, 5 * ui_scale_});
    if (ImGui::BeginTable("##characters", 4,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingStretchProp,
                          {0, height})) {
        if (changed)
            ImGui::SetScrollY(0);
        ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 65 * ui_scale_);
        ImGui::TableSetupColumn(text_.inventory.character.c_str(),
                                ImGuiTableColumnFlags_WidthStretch, 2.F);
        ImGui::TableSetupColumn(text_.guide.factions.c_str(), ImGuiTableColumnFlags_WidthStretch,
                                1.F);
        ImGui::TableSetupColumn("##availability", ImGuiTableColumnFlags_WidthFixed,
                                108 * ui_scale_);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(rows));
        while (clip.Step())
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
                auto const &c = world.character_at(query.empty() ? row : matches[row]);
                CharacterId id{c.keyid};
                bool occupied = world.controlled(id);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(c.keyid));
                ImGui::BeginDisabled(occupied || c.dead || pending.has_value());
                if (ImGui::Selectable(std::to_string(c.keyid).c_str(), pending == id,
                                      ImGuiSelectableFlags_SpanAllColumns))
                    actions.control_target = id;
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(names.character(c).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(text_.character.faction_name(c.faction).c_str());
                ImGui::TableNextColumn();
                if (c.dead)
                    ImGui::TextUnformatted(text_.character.dead.c_str());
                else if (occupied)
                    ImGui::TextUnformatted(menu.occupied.c_str());
                else if (pending == id)
                    ImGui::TextUnformatted(menu.joining.c_str());
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::Spacing();
    actions.quit = ImGui::Button(menu.quit.c_str());
    ImGui::End();
    return actions;
}

GameUiActions GameUi::update(GameUiContext const &info)
{
    character_preview_.reset();
    GameUiActions actions;
    auto const &debug_text = text_.debug;
    auto const &names = info.presentation.dialogs(language_).names();

    apply_ui_scale(ui_scale_);

    if (map_.open()) {
        auto const position = info.world.player(info.player_id).pose.position();
        map_.draw(info.presentation.continent(), {position.x, position.z}, text_);
        return actions;
    }

    if (state_ == State::InGame) {
        auto const &archer = info.world.player(info.player_id);
        gameplay_feedback(info);
        if (archer.ranged && !archer.dead && !info.player_view.oblique() && !commanding()) {
            auto const &camera = info.player_view.camera();
            // Project the launch direction from the actual origin, including the third-person
            // offset.
            auto const sight = archer.pose.eye_position() +
                               (archer.bow_draw ? archer.bow_aim : camera.forward()) * 12.F;
            auto const clip = camera.view_projection_matrix() * glm::vec4{sight, 1};
            if (clip.w > 0) {
                auto const *viewport = ImGui::GetMainViewport();
                ImVec2 const center{
                    viewport->Pos.x + viewport->Size.x * (1 + clip.x / clip.w) * .5F,
                    viewport->Pos.y + viewport->Size.y * (1 - clip.y / clip.w) * .5F};
                auto *draw = ImGui::GetForegroundDrawList();
                auto const radius = (10 - 5 * archer.bow_draw.value_or(0)) * ui_scale_;
                draw->AddCircle(center, radius, IM_COL32(25, 25, 25, 220), 24, 3 * ui_scale_);
                draw->AddCircle(center, radius, IM_COL32(255, 245, 215, 255), 24, ui_scale_);
            }
        }
        if (auto progress = info.world.players.at(info.player_id).pruning_progress) {
            auto const *viewport = ImGui::GetMainViewport();
            auto const width = 240.0F * ui_scale_;
            auto const height = 12.0F * ui_scale_;
            ImVec2 const start{viewport->Pos.x + (viewport->Size.x - width) * .5F,
                               viewport->Pos.y + viewport->Size.y * .5F + 32 * ui_scale_};
            auto *draw = ImGui::GetForegroundDrawList();
            draw->AddRectFilled(start, {start.x + width, start.y + height},
                                IM_COL32(25, 25, 25, 220));
            draw->AddRectFilled(start, {start.x + width * *progress, start.y + height},
                                IM_COL32(210, 175, 105, 255));
            char const *label = text_.hud.pruning.c_str();
            auto const text_size = ImGui::CalcTextSize(label);
            draw->AddText(
                {start.x + (width - text_size.x) * .5F, start.y - text_size.y - 6 * ui_scale_},
                IM_COL32(255, 255, 255, 255), label);
        }
    }

    // The debug page belongs to the overlay: during play the screen shows the game, and
    // Esc brings both the page and the menu back together.
    if (state_ != State::InGame) {
        float const scale = ui_scale();
        ImGui::SetNextWindowSize({380.0F * scale, 710.0F * scale}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints({300.0F * scale, 0.0F}, {FLT_MAX, FLT_MAX});
        ImGui::Begin((debug_text.title + "###debug_title").c_str());
        auto const minutes = static_cast<int>(info.presentation.time_of_day() * 60.0);
        show_text(debug_text.time, minutes / 60, minutes % 60);
        if (local_host_) {
            ImGui::TextUnformatted(debug_text.speed.c_str());
            ImGui::SameLine();
            float rate = info.presentation.time_rate();
            ImGui::SetNextItemWidth(90.0F * ui_scale_);
            bool changed = ImGui::InputFloat("##time-rate-input", &rate, 0, 0, "%.2f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180.0F * ui_scale_);
            changed |=
                ImGui::SliderFloat("##time-rate-slider", &rate, 0.01F, 100.0F, "%.2fx",
                                   ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            if (changed && std::isfinite(rate))
                actions.time_rate = std::clamp(rate, 0.01F, 100.0F);
        }
        float flight_speed = info.debug_flight_speed;
        if (ImGui::SliderFloat((debug_text.flight + "###debug_flight").c_str(), &flight_speed, 0.1F,
                               100.0F, "%.2fx",
                               ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
            actions.debug_flight_speed = flight_speed;
        if (ImGui::CollapsingHeader((debug_text.terrain + "###debug_terrain").c_str())) {
            auto const &pose = info.world.player(info.player_id).pose;
            if (auto const &water = info.world.water)
                show_text(debug_text.weather,
                          water->snowing(pose.position().y) ? debug_text.snow.c_str()
                          : water->raining                  ? debug_text.rain.c_str()
                                                            : debug_text.clear.c_str(),
                          info.presentation.water_depth(pose.position()));
            show_text(debug_text.collapsed, info.world.terrain.ruins().size());
            if (local_host_) {
                ImGui::SliderFloat((debug_text.ahead + "###debug_ahead").c_str(), &brush_distance_,
                                   0, 5, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat((debug_text.height + "###debug_height").c_str(), &brush_height_,
                                   -3, 3, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat((debug_text.radius + "###debug_radius").c_str(), &brush_radius_,
                                   0.25F, 2, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat((debug_text.power + "###debug_power").c_str(), &brush_power_, 1,
                                   25, "%.1f", ImGuiSliderFlags_AlwaysClamp);
                auto const point = pose.position() + pose.heading() * brush_distance_ +
                                   glm::vec3(0, brush_height_, 0);
                bool const dig = ImGui::Button((debug_text.dig + "###debug_dig").c_str());
                ImGui::SameLine();
                bool const fill = ImGui::Button((debug_text.fill + "###debug_fill").c_str());
                if (dig || fill)
                    actions.terrain_edit = TerrainEdit{
                        point,
                        point,
                        brush_radius_,
                        brush_power_,
                        dig ? TerrainMaterial::Air : TerrainMaterial::Soil,
                        brush_distance_ > 0 ? point - pose.eye_position() : glm::vec3{0, -1, 0}};
            }
        }
        int density = info.presentation.grass_density();
        auto const density_label = std::format("{}%%", density * 25);
        if (ImGui::SliderInt((debug_text.grass + "###debug_grass").c_str(), &density, 0, 8,
                             density_label.c_str(), ImGuiSliderFlags_AlwaysClamp))
            actions.grass_density = std::clamp(density, 0, 8);
        if (info.fog) {
            auto &fog = *info.fog;
            ImGui::Checkbox((debug_text.fog + "###debug_fog").c_str(), &fog.enabled);
            ImGui::BeginDisabled(!fog.enabled);
            float start = fog.start;
            float end = fog.end;
            bool fog_changed =
                ImGui::DragFloat((debug_text.start + "###debug_start").c_str(), &start, 10, 0,
                                 end - 1, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            fog_changed |=
                ImGui::DragFloat((debug_text.end + "###debug_end").c_str(), &end, 25, start + 1,
                                 1000000, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            if (fog_changed && std::isfinite(start) && std::isfinite(end) && start >= 0 &&
                end > start) {
                fog.start = start;
                fog.end = end;
            }
            ImGui::EndDisabled();
        }
        clouds(info.clouds, debug_text);
        if (local_host_) {
            if (ImGui::Button((text_.save.open + "###save_open").c_str()))
                open_save(info.current_save == quick_save_slot ? std::string_view{}
                                                               : info.current_save);
            if (ImGui::Button((text_.save.load_title + "###save_load_title").c_str())) {
                open_load();
                actions.refresh_saves = true;
            }
            ImGui::TextUnformatted(save_status().c_str());
        }
        auto const &interaction_target = info.world.players.at(info.player_id).interaction_target;
        show_text(debug_text.target,
                  interaction_target ? names.character(info.world.character(*interaction_target))
                                     : debug_text.missing);
        if (ImGui::Button((text_.menu.close + "###menu_close").c_str()))
            state_ = State::InGame;

        info.music.controls(text_.music);

        ImGui::End();
    }
    info.music.update(text_.music);

    constexpr ImGuiWindowFlags menu_flags =
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;
    switch (state_) {
    case State::MainMenu:
        ImGui::Begin((text_.menu.title + "###menu_title").c_str(), nullptr, menu_flags);
        if (ImGui::Button((text_.menu.start + "###menu_start").c_str()))
            actions.start = true; // TODO
        if (local_host_ && ImGui::Button((text_.menu.load + "###menu_load").c_str())) {
            open_load();
            actions.refresh_saves = true;
        }
        if (ImGui::Button(text_.guide.title.c_str())) {
            state_ = State::InGame;
            toggle_player_info(Page::Guide);
        }
        if (ImGui::Button((text_.menu.settings + "###menu_settings").c_str()))
            state_ = State::InSettings;
        if (ImGui::Button((text_.menu.quit + "###menu_quit").c_str()))
            actions.quit = true;
        ImGui::End();
        break;
    case State::InSettings: {
        ImGui::Begin((text_.settings.title + "###settings_title").c_str(), nullptr, menu_flags);
        int language = static_cast<int>(language_);
        ImGui::SetNextItemWidth(180.0F * ui_scale_);
        if (ImGui::Combo((text_.settings.language + "###language").c_str(), &language,
                         "English\0简体中文\0"))
            set_language(static_cast<Language>(language));
        if (ImGui::SliderFloat((text_.settings.volume + "###settings_volume").c_str(), &volume_, 0,
                               100))
            actions.volume = volume_;
        float ui_scale_percent = ui_scale_ * 100.0F;
        ImGui::SetNextItemWidth(180.0F * ui_scale_);
        if (ImGui::SliderFloat((text_.settings.scale + "###settings_scale").c_str(),
                               &ui_scale_percent, 100.0F, 200.0F, "%.0f%%",
                               ImGuiSliderFlags_AlwaysClamp))
            ui_scale_ = std::clamp(ui_scale_percent / 100.0F, minimum_ui_scale, maximum_ui_scale);
        if (ImGui::IsItemDeactivatedAfterEdit())
            persist_settings();
        if (ImGui::Button((text_.settings.reset + "###settings_reset").c_str())) {
            ui_scale_ = default_ui_scale;
            persist_settings();
        }
        if (ImGui::Button((text_.settings.back + "###settings_back").c_str()))
            state_ = State::MainMenu;
        ImGui::End();
        break;
    }
    case State::InGame:
        break;
    }
    if (save_open_) {
        ImGui::Begin((text_.save.title + "###save_title").c_str(), &save_open_,
                     ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::InputText((text_.save.name + "###save_name").c_str(), save_name_.data(),
                         save_name_.size());
        auto const name = std::string_view{save_name_.data()};
        bool const overwrite = std::ranges::find(info.saves, name) != info.saves.end();
        bool const reserved =
            std::ranges::equal(name, quick_save_slot, [](unsigned char c, char lower) {
                return std::tolower(c) == lower;
            });
        if (reserved)
            ImGui::TextUnformatted(text_.save.reserved.c_str());
        else if (overwrite)
            ImGui::TextUnformatted(text_.save.warning.c_str());
        ImGui::BeginDisabled(name.empty() || reserved);
        if (ImGui::Button(overwrite ? (text_.save.overwrite + "###save_overwrite").c_str()
                                    : (text_.save.save + "###save_save").c_str()))
            actions.save = std::string{name};
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button((text_.save.cancel + "###save_cancel").c_str()))
            save_open_ = false;
        ImGui::TextUnformatted(save_status().c_str());
        ImGui::End();
    }
    if (load_open_) {
        ImGui::Begin((text_.save.load_title + "###save_load_title").c_str(), &load_open_,
                     ImGuiWindowFlags_AlwaysAutoResize);
        if (ImGui::Button((text_.save.refresh + "###save_refresh").c_str()))
            actions.refresh_saves = true;
        if (info.saves.empty())
            ImGui::TextUnformatted(text_.save.empty.c_str());
        for (auto const &name : info.saves) {
            ImGui::PushID(name.c_str());
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine();
            if (ImGui::Button((text_.save.load + "###save_load").c_str()))
                actions.load = name;
            ImGui::PopID();
        }
        ImGui::TextUnformatted(text_.save.replace.c_str());
        ImGui::TextUnformatted(save_status().c_str());
        if (ImGui::Button((text_.save.cancel + "###save_cancel").c_str()))
            load_open_ = false;
        ImGui::End();
    }

    if (player_info_opened_ && !save_open_ && !load_open_)
        player_info(info, actions);

    return actions;
}

std::vector<ScreenTextItem> GameUi::screen_labels(WorldSnapshot const &world, PlayerId observer,
                                                  WorldPresentation const &presentation,
                                                  FrameExtent extent) const
{
    if (map_.open())
        return {};

    auto const [w, h] = extent;
    auto const &atlas = presentation.font().atlas();
    auto const &hud = text_.hud;
    auto const &messages = presentation.dialogs(language_);
    auto const location = presentation.location(hud);
    auto const &player = world.players.at(observer);
    auto const &character = world.character(player.character_id);
    auto const &io = ImGui::GetIO();
    // Logical sizes at the default UI setting. The text pass consumes framebuffer pixels.
    float const scale = io.DisplayFramebufferScale.y * ui_scale_ / default_ui_scale;
    float const margin = 14.F * scale;
    float const width = std::max(1.F, w - 2 * margin);
    float const hud_height = atlas.line_height_for_em(14.F * scale);
    float const speech_height = atlas.line_height_for_em(18.F * scale);
    float const response_height = atlas.line_height_for_em(16.F * scale);
    std::vector<ScreenTextItem> labels;
    auto const position = character.pose.position();
    ScreenTextItem runtime_info{
        .text = format_text(hud.runtime, w, h, io.Framerate, presentation.lighting_name(hud),
                            presentation.output().exposure, position.x, position.y, position.z),
        .line_height = atlas.line_height_for_em(13.F * scale),
        .max_width = width * .35F,
    };
    auto const metrics = text::measure_text(atlas, runtime_info.text, runtime_info.line_height,
                                            runtime_info.max_width);
    float const runtime_top =
        gameplay_enabled() && !map_.pins().empty() ? TravelMap::guidance_height * scale : margin;
    runtime_info.position = {w - metrics.width - margin, runtime_top};
    labels.push_back(std::move(runtime_info));

    // Leave the top centre clear for the health bar.
    float y = 54.F * scale;
    auto add_hud = [&](std::string message) {
        if (message.empty())
            return;
        float const available = y < runtime_top + metrics.height
                                    ? std::max(1.F, width - metrics.width - margin)
                                    : width;
        labels.push_back({.text = std::move(message),
                          .position = {margin, y},
                          .line_height = hud_height,
                          .max_width = available});
        y += text::measure_text(atlas, labels.back().text, hud_height, available).height +
             2.F * scale;
    };
    add_hud(std::format("{} | {} / {}", messages.names().character(character), location.region,
                        location.place));

    auto const &party = world.party(character.party_id);
    auto roster = format_text(hud.party, party.members().size());
    if (character.ranged || character.stamina < 1.F)
        roster += std::format(" | {} {:.0f}%", text_.inventory.stamina, 100 * character.stamina);
    if (character.ranged) {
        auto const ammo = character.ammo ? character.ammo : game::arrow.keyid;
        roster +=
            std::format(" | {} {} | {} {}", messages.item_name(ammo),
                        character.bag.quantity_of(ammo), text_.inventory.skill, character.archery);
        if (character.bow_draw)
            roster += std::format("  {:.0f}%", *character.bow_draw * 100);
    }
    for (auto const &c : party.contracts())
        if (c.missed_weeks) {
            roster +=
                " | " +
                format_text(hud.owed,
                            messages.names().character(world.character(CharacterId{c.member})),
                            c.arrears(), c.missed_weeks == 2 ? hud.leaving : "");
            break;
        }
    add_hud(std::move(roster));
    if (local_host_)
        add_hud(save_status());
    if (character.pose.debug_flying)
        add_hud(hud.flight);
    auto const *dialog = player.dialog ? &*player.dialog : nullptr;
    if (dialog)
        add_hud(messages.end_conversation());
    if (!player.pruning_progress &&
        (player.pickup_resource || player.ore_target || player.tree_target ||
         player.interaction_target) &&
        !dialog && !character.dead && !world.relations.detained(character.keyid)) {
        auto const &bag = world.player(observer).bag;
        auto const pickup = [&](game::ResourceDefinition const &resource, bool room) {
            return format_text(room ? hud.pickup : hud.full, messages.item_name(resource.keyid));
        };
        std::string prompt;
        if (player.pickup_resource) {
            auto const &resource = *game::find_resource(*player.pickup_resource);
            prompt = pickup(resource, bag.can_exchange(nullptr, &resource));
        }
        else if (player.ore_target)
            prompt = pickup(game::pig_iron,
                            bag.max_weight() - bag.total_weight() >= game::pig_iron.weight);
        else if (player.tree_target) {
            if (player.tree_target->action == TreeInteractionAction::Prune)
                prompt = hud.prune;
            else if (player.tree_target->action == TreeInteractionAction::Cut)
                prompt = text_.guide.cut;
            else
                prompt =
                    pickup(game::wood, bag.max_weight() - bag.total_weight() >= game::wood.weight);
        }
        else
            prompt = messages.talk(
                         messages.names().character(world.character(*player.interaction_target))) +
                     "   " + text_.guide.nearby;
        auto const height = text::measure_text(atlas, prompt, speech_height, width).height;
        labels.push_back({.text = std::move(prompt),
                          .position = {w * .5F, (h - height) * .5F},
                          .line_height = speech_height,
                          .max_width = width,
                          .center_x = true});
    }

    if (player.service && (dialog || player.service->point == ServicePoint::Bed)) {
        auto const &v = *player.service;
        auto const hour = static_cast<int>(world.time_of_day());
        auto const &occupancy = hud.occupancy[v.mine ? 2 : v.occupied ? 1 : 0];
        std::string message;
        if (v.sleeping)
            message = format_text(hud.sleeping, hour);
        else if (v.point == ServicePoint::Market)
            message = v.open ? format_text(hud.market, hour, v.stock, v.grain, v.coins, v.price,
                                           v.buyback, v.wood_stock, v.wood_held)
                             : hud.closed;
        else if (v.point == ServicePoint::Counter)
            message =
                format_text(hud.counter, hour, v.stock, v.coins, meal_price, bed_price, occupancy);
        else
            message = format_text(hud.bed, occupancy);
        if (v.result != ServiceResult::None && !v.sleeping)
            message += "\n" + hud.service_result[static_cast<unsigned>(v.result) - 1];
        add_hud(std::move(message));
    }
    if (!dialog && player.ore_hint && !player.pickup_resource && !player.ore_target &&
        !player.tree_target && !player.interaction_target) {
        auto const &hint = *player.ore_hint;
        auto message = hint.state == OreHint::State::Mine ? hud.mine
                       : hint.state == OreHint::State::Collect
                           ? hud.collect
                           : format_text(hud.recovery, std::ceil(hint.seconds_remaining));
        add_hud(std::move(message));
    }
    if (dialog) {
        auto const &speaker = world.character(dialog->speaker);
        auto const &line = *speaker.speech;
        auto const first = labels.size();
        float height = 0;
        auto add_line = [&](std::string message, float line_height) {
            labels.push_back({.text = std::move(message),
                              .position = {w * .5F, height},
                              .line_height = line_height,
                              .max_width = width,
                              .center_x = true});
            height += text::measure_text(atlas, labels.back().text, line_height, width).height;
        };
        add_line(std::format("{}: {}", messages.names().character(speaker), messages.speech(line)),
                 speech_height);
        for (auto const &[index, response] :
             std::views::zip(std::views::iota(0), dialog->responses)) {
            add_line(std::format("{}. {}", index + 1, messages.response(line, response)),
                     response_height);
            if (!dialog->response_enabled.empty() && !dialog->response_enabled[index])
                labels.back().color = glm::vec3{0.45F};
        }
        auto const top = std::max(margin, std::min(h * .7F, h - height - margin));
        for (auto &label : std::span{labels}.subspan(first))
            label.position.y += top;
    }

    return labels;
}

void GameUi::gameplay_feedback(GameUiContext const &info)
{
    auto const &world = info.world;
    auto const &actor = world.player(info.player_id);
    auto const &guide = text_.guide;
    auto const &relations = world.relations;
    bool const same = observer_ == actor.keyid;
    bool const detained = relations.detained(actor.keyid);
    auto const &messages = info.presentation.dialogs(language_);
    auto const &items = actor.bag.quantities();
    std::string changes;
    auto add = [&](std::string line) {
        if (!changes.empty())
            changes += '\n';
        changes += line;
    };
    if (!same) {
        notice_.clear();
        last_items_.clear();
        last_opinions_.clear();
    }
    if (detained && !detained_)
        notice_.clear();
    if (same && last_health_ > actor.health) {
        add(format_text(guide.hurt, last_health_ - actor.health));
        hit_seconds_ = .8F;
    }
    if (!same)
        hit_seconds_ = 0;
    hit_seconds_ -= ImGui::GetIO().DeltaTime;
    if (same && detained_ && !detained)
        add(guide.released);
    for (auto const &[id, count] : items) {
        auto &old = last_items_[id];
        if (same && old != count)
            add(format_text(guide.change, messages.item_name(id), int(count) - int(old)));
        old = count;
    }
    std::erase_if(last_items_, [&](auto const &entry) {
        if (items.contains(entry.first))
            return false;
        add(format_text(guide.change, messages.item_name(entry.first), -int(entry.second)));
        return true;
    });
    auto const faction = world.party(actor.party_id).faction();
    for (auto const &[id, name] : world.factions) {
        auto const opinion = relations.relation(faction, id).opinion;
        auto &old = last_opinions_[id];
        if (same && old != opinion)
            add(format_text(guide.opinion, text_.character.faction_name(name), opinion - old));
        old = opinion;
    }
    for (auto const &crime : relations.crimes) {
        if (crime.offender != actor.keyid)
            continue;
        auto old = std::ranges::find(last_crimes_, crime.faction, &Crime::faction);
        auto const before = old == last_crimes_.end() ? 0U : old->fine;
        if (same && crime.fine > before)
            add(format_text(guide.crime, crime.fine - before));
        if (same && before && !crime.fine && !crime.sentence)
            add(format_text(guide.paid, before));
    }
    last_crimes_.clear();
    for (auto const &crime : relations.crimes)
        if (crime.offender == actor.keyid)
            last_crimes_.push_back(crime);
    last_health_ = actor.health;
    observer_ = actor.keyid;
    detained_ = detained;
    if (!changes.empty()) {
        notice_ = std::move(changes);
        notice_seconds_ = 2.5F;
    }
    notice_seconds_ -= ImGui::GetIO().DeltaTime;
    if (player_info_opened_)
        return;
    auto const *viewport = ImGui::GetMainViewport();
    auto const &party = world.party(actor.party_id);
    auto const &player = world.players.at(info.player_id);
    float top = 12 * ui_scale_;
    float bottom = 18 * ui_scale_;
    if (gameplay_enabled() && !map_.pins().empty()) {
        auto const position = actor.pose.position();
        auto const heading = info.player_view.camera().heading();
        auto const scale = ui_scale_ / default_ui_scale;
        map_.draw_guidance({position.x, position.z}, {heading.x, heading.z}, scale);
        top = bottom = TravelMap::guidance_height * scale;
    }
    if (!command_overlay() && !player.dialog && !player.service && !actor.dead && !detained &&
        party.leader() == player.character_id && (selection_ || !party.formations().empty())) {
        auto const &labels = text_.formation;
        ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * .5F,
                                 viewport->WorkPos.y + viewport->WorkSize.y - bottom},
                                ImGuiCond_Always, {.5F, 1});
        ImGui::SetNextWindowBgAlpha(.8F);
        if (ImGui::Begin("##groups", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing)) {
            auto group_label = [&](unsigned number, std::string const &label) {
                auto const width = ImGui::CalcTextSize(label.c_str()).x;
                if (number &&
                    ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + width + 24 * ui_scale_ <
                        viewport->WorkSize.x * .9F)
                    ImGui::SameLine(0, 18 * ui_scale_);
                ImGui::TextColored(!selection_ && group_ == number
                                       ? ImVec4{1, .76F, .32F, 1}
                                       : ImGui::GetStyleColorVec4(ImGuiCol_Text),
                                   "%s", label.c_str());
            };
            if (selection_) {
                ImGui::TextColored(
                    {1, .76F, .32F, 1}, "%s",
                    format_text(labels.selected, selection_->members.size()).c_str());
                ImGui::SameLine(0, 18 * ui_scale_);
            }
            group_label(0, "0  " + labels.all);
            for (auto const &unit : party.formations()) {
                group_label(unit.number,
                            std::format("{}  {} · {}", unit.number, unit.members.size(),
                                        unit.routing
                                            ? labels.route
                                            : labels.orders[std::to_underlying(unit.order)]));
            }
            if (group_ && std::ranges::find(party.formations(), group_, &Formation::number) ==
                              party.formations().end())
                group_label(group_, std::format("{}  0", group_));
        }
        ImGui::End();
    }
    ImGui::SetNextWindowPos(
        {viewport->WorkPos.x + viewport->WorkSize.x * .5F, viewport->WorkPos.y + top},
        ImGuiCond_Always, {.5F, 0});
    auto const &feedback = player.feedback;
    if (hit_seconds_ > 0 && !actor.dead && !detained) {
        auto const &camera = info.player_view.camera();
        auto const right = camera.right();
        auto const from = feedback.hit_from;
        auto const projected =
            glm::vec2{glm::dot(right, from), glm::dot(glm::cross(right, glm::vec3{0, 1, 0}), from)};
        if (glm::length(projected) > 0) {
            auto const dir = glm::normalize(projected);
            auto const side = glm::vec2{-dir.y, dir.x};
            auto point = [&](float along, float across) {
                auto const offset = (along * dir + across * side) * ui_scale_;
                return ImVec2{viewport->Pos.x + viewport->Size.x * .5F + offset.x,
                              viewport->Pos.y + viewport->Size.y * .5F + offset.y};
            };
            ImGui::GetForegroundDrawList()->AddTriangleFilled(
                point(86, 0), point(70, -10), point(70, 10), IM_COL32(235, 79, 49, 220));
        }
    }
    ImGui::SetNextWindowBgAlpha(.76F);
    if (ImGui::Begin("##gameplay_status", nullptr,
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoDecoration |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing)) {
        if (actor.dead)
            ImGui::TextColored(accent, "%s", text_.character.dead.c_str());
        else {
            show_text(guide.health, actor.health, actor.max_health);
            for (auto const &crime : last_crimes_) {
                auto const name = text_.character.faction_name(world.factions.at(crime.faction));
                if (crime.sentence > 0)
                    show_text(guide.custody, name, crime.sentence);
                else if (crime.fine)
                    show_text(guide.fine, name, crime.fine);
            }
            if (actor.ranged && !actor.bag.quantity_of(actor.ammo ? actor.ammo : game::arrow.keyid))
                ImGui::TextUnformatted(guide.empty_ammo.c_str());
        }
        if (!actor.dead && notice_seconds_ > 0)
            ImGui::TextColored(accent, "%s", notice_.c_str());
        if (feedback.remaining > 0 && !detained && !actor.dead)
            ImGui::TextUnformatted(guide.result[std::to_underlying(feedback.result)].c_str());
    }
    ImGui::End();
}

void GameUi::panel_keys(GameInputRouter const &router)
{
    if (router.pressed(GameAction::ToggleMap))
        map_.toggle();
    else if (router.pressed(GameAction::SwitchMapView))
        map_.switch_view();
    else if (router.pressed(GameAction::RecenterMap))
        map_.recenter();
    else if (router.pressed(GameAction::ClosePlayerInfo))
        player_info_opened_ = false;
    else if (router.pressed(GameAction::ToggleJournal))
        toggle_player_info(Page::Journal);
    else if (router.pressed(GameAction::ToggleGuide))
        toggle_player_info(Page::Guide);
    else if (router.pressed(GameAction::ToggleRelations))
        toggle_player_info(Page::Relations);
    else if (router.pressed(GameAction::TogglePlayerInfo))
        toggle_player_info();
    else if (router.pressed(GameAction::ToggleMenu))
        toggle_menu();
}

void GameUi::toggle_player_info(Page page)
{
    if (state_ != State::InGame || save_open_ || load_open_)
        return;
    player_info_opened_ = !player_info_opened_ || page_ != page;
    page_ = page;
}

void GameUi::player_info(GameUiContext const &info, GameUiActions &actions)
{
    float const scale = ui_scale();
    auto const *viewport = ImGui::GetMainViewport();
    ImVec2 const max_size{std::max(1.0F, viewport->WorkSize.x - 24.0F * scale),
                          std::max(1.0F, viewport->WorkSize.y - 24.0F * scale)};
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * 0.5F,
                             viewport->WorkPos.y + viewport->WorkSize.y * 0.5F},
                            ImGuiCond_FirstUseEver, {0.5F, 0.5F});
    ImGui::SetNextWindowSize(
        {std::min(1240.0F * scale, max_size.x), std::min(780.0F * scale, max_size.y)},
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(
        {std::min(760.0F * scale, max_size.x), std::min(580.0F * scale, max_size.y)}, max_size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * scale, 16 * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0F * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {12 * scale, 8 * scale});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(24, 28, 31, 255));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(35, 40, 43, 255));
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(104, 86, 55, 255));
    PanelText const labels{text_.character, text_.inventory, info.presentation.dialogs(language_),
                           text_.save.cancel};
    std::string const campaign_title = language_ == Language::English ? "Campaign" : "征途";
    auto const &title = page_ == Page::Journal     ? text_.journal.title
                        : page_ == Page::Campaign  ? campaign_title
                        : page_ == Page::Guide     ? text_.guide.title
                        : page_ == Page::Relations ? text_.debug.relations
                        : page_ == Page::Factions  ? text_.guide.factions
                                                   : text_.character.title;
    if (ImGui::Begin((title + "###character_inventory").c_str(), &player_info_opened_,
                     ImGuiWindowFlags_HorizontalScrollbar)) {
        auto const &guide = text_.guide;
        auto const &debug_text = text_.debug;
        auto const &names = labels.messages.names();
        auto tab = [&](Page page, std::string const &title) {
            if (ImGui::RadioButton(title.c_str(), page_ == page))
                page_ = page;
        };
        tab(Page::Character, text_.character.title);
        ImGui::SameLine();
        tab(Page::Relations, debug_text.relations);
        ImGui::SameLine();
        tab(Page::Factions, guide.factions);
        ImGui::SameLine();
        tab(Page::Guide, guide.title);
        ImGui::SameLine();
        tab(Page::Journal, text_.journal.title);
        if (info.world.campaign) {
            ImGui::SameLine();
            tab(Page::Campaign, campaign_title);
        }
        ImGui::Separator();
        auto const &feedback = info.world.players.at(info.player_id).feedback;
        if (feedback.remaining > 0)
            ImGui::TextColored(accent, "%s",
                               guide.result[std::to_underlying(feedback.result)].c_str());
        auto const button = [&](char const *label, SocialAction action, std::uint32_t target) {
            if (ImGui::SmallButton(
                    (std::string{label} + "###social_" + std::to_string(std::to_underlying(action)))
                        .c_str()))
                actions.social = SocialRequest{action, target};
        };
        using enum SocialAction;

        if (page_ == Page::Journal)
            journal(info);
        else if (page_ == Page::Guide) {
            ImGui::InputTextWithHint("##guide", guide.search.c_str(), guide_search_.data(),
                                     guide_search_.size());
            std::string_view query{guide_search_.data()};
            auto matches = [&](unsigned i) {
                return guide.topics[i].contains(query) || guide.pages[i].contains(query);
            };
            if (ImGui::BeginChild("topics", {190 * scale, 0}, ImGuiChildFlags_Borders)) {
                for (unsigned i = 0; i < guide.topics.size(); ++i) {
                    if (!matches(i))
                        continue;
                    if (!matches(topic_))
                        topic_ = i;
                    if (ImGui::Selectable(guide.topics[i].c_str(), i == topic_))
                        topic_ = i;
                }
            }
            ImGui::EndChild();
            ImGui::SameLine();
            if (ImGui::BeginChild("article", {}, ImGuiChildFlags_Borders)) {
                ImGui::Spacing();
                if (!matches(topic_))
                    ImGui::TextDisabled("%s", guide.hint.c_str());
                else {
                    panel_heading(guide.topics[topic_].c_str());
                    ImGui::TextWrapped("%s", guide.pages[topic_].c_str());
                }
            }
            ImGui::EndChild();
        }
        else if (page_ == Page::Campaign && info.world.campaign) {
            auto const &world = info.world;
            auto const &actor = world.player(info.player_id);
            auto const &state = *world.campaign;
            auto const &view = *world.players.at(info.player_id).campaign;
            auto const x = actor.keyid;
            auto const en = language_ == Language::English;
            auto command = [&](char const *label, SocialAction action, unsigned target,
                               unsigned item = 0) {
                ImGui::PushID(static_cast<int>(target));
                ImGui::PushID(static_cast<int>(item));
                if (ImGui::SmallButton(label))
                    actions.social = SocialRequest{action, target, item};
                ImGui::PopID();
                ImGui::PopID();
            };
            ImGui::Text("Moneta  %u", actor.bag.quantity_of(game::moneta.keyid));
            if (view.escape) {
                command(format_text(en ? "Escape to market (-{} max)" : "逃往市场（最多损失 {}）",
                                    Campaign::max_escape_cost)
                            .c_str(),
                        Escape, x);
            }
            else if (auto horse = state.horse_for(x)) {
                ImGui::SameLine();
                if (horse->dead())
                    ImGui::TextDisabled("%s", en ? "Horse killed" : "坐骑已死亡");
                else {
                    ImGui::Text(en ? "Horse  %.0f / %.0f HP" : "坐骑  %.0f / %.0f HP", horse->hp(),
                                Horse::max_health);
                    if (horse->rider && view.ride)
                        command(en ? "Dismount [E]" : "下马 [E]", Ride, x);
                    else if (!horse->rider) {
                        auto distance = glm::distance(actor.pose.position(), horse->position());
                        ImGui::Text(en ? "Horse  %.1f m   X %.1f  Z %.1f"
                                       : "马匹  %.1f 米   X %.1f  Z %.1f",
                                    distance, horse->x, horse->z);
                        if (view.ride) {
                            ImGui::SameLine();
                            command(en ? "Mount [E]" : "上马 [E]", Ride, x);
                        }
                    }
                }
            }
            ImGui::SeparatorText(en ? "Markets" : "市场");
            for (auto const &m : view.markets) {
                auto const &v = world.character({m.vendor});
                auto const distance = glm::distance(actor.pose.position(), v.pose.position());
                ImGui::Text("%s   %.0f m   X %.0f   Z %.0f", names.character(v).c_str(), distance,
                            v.pose.position().x, v.pose.position().z);
                if (!m.accessible)
                    continue;
                ImGui::PushID(static_cast<int>(m.vendor));
                if (m.buy_horse)
                    command(format_text(en ? "Buy horse  {}" : "买马  {}", Campaign::horse_price)
                                .c_str(),
                            BuyHorse, m.vendor);
                if (m.buy_land)
                    command(format_text(en ? "Buy farm  {}" : "购买农田  {}", Holding::land_price)
                                .c_str(),
                            PurchaseLand, m.vendor);
                if (m.expand) {
                    ImGui::Text(en ? "Fields %u   Grain %u" : "农田 %u   存粮 %u", m.fields,
                                m.harvest);
                    command(format_text(en ? "Expand (-{} wood)" : "开垦（木材 {}）",
                                        Holding::wood_per_field)
                                .c_str(),
                            ExpandFarm, m.vendor);
                    if (m.harvest) {
                        ImGui::SameLine();
                        command(en ? "Harvest" : "收粮", Harvest, m.vendor);
                    }
                }
                if (m.delivery) {
                    command(
                        format_text(en ? "Supply {} grain  +{}" : "缺粮委托  交付 {} 袋粮食  +{}",
                                    Holding::delivery_quantity, m.delivery)
                            .c_str(),
                        Deliver, m.vendor);
                }
                if (!ImGui::TreeNodeEx(en ? "Trade" : "买卖商品", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::PopID();
                    continue;
                }
                ImGui::TextDisabled(en ? "Available space  %.2f kg" : "背包剩余容量  %.2f kg",
                                    (actor.bag.max_weight() - actor.bag.total_weight()) / 1000.);
                if (ImGui::BeginTable("trade", 6,
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
                    ImGui::TableSetupColumn(en ? "Item" : "商品",
                                            ImGuiTableColumnFlags_WidthStretch, 2);
                    ImGui::TableSetupColumn(en ? "Stock" : "库存");
                    ImGui::TableSetupColumn(en ? "Carried" : "持有");
                    ImGui::TableSetupColumn(en ? "Per trade" : "每次交易数量");
                    ImGui::TableSetupColumn(en ? "Buy" : "买入");
                    ImGui::TableSetupColumn(en ? "Sell" : "卖出");
                    ImGui::TableHeadersRow();
                    for (auto const &[id, held, stock, price] : m.items) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(labels.messages.item_name(id).c_str());
                        ImGui::TableNextColumn();
                        ImGui::Text("%u", stock);
                        ImGui::TableNextColumn();
                        ImGui::Text("%u", held);
                        ImGui::TableNextColumn();
                        ImGui::Text("%u", price.quantity);
                        ImGui::TableNextColumn();
                        ImGui::BeginDisabled(stock < price.quantity);
                        command(format_text(en ? "Buy {}" : "买 {}", price.buy).c_str(), Buy,
                                m.vendor, id);
                        ImGui::EndDisabled();
                        ImGui::TableNextColumn();
                        ImGui::BeginDisabled(held < price.quantity);
                        command(format_text(en ? "Sell {}" : "卖 {}", price.sell).c_str(), Sell,
                                m.vendor, id);
                        ImGui::EndDisabled();
                    }
                    ImGui::EndTable();
                }
                ImGui::TreePop();
                ImGui::PopID();
            }
            for (auto id : view.ransoms) {
                ImGui::TextUnformatted(names.character(world.character({id})).c_str());
                ImGui::SameLine();
                command(format_text(en ? "Ransom  +{}" : "交俘领赎金  +{}", Campaign::ransom_fee)
                            .c_str(),
                        Ransom, id);
            }
            ImGui::SeparatorText(en ? "Outposts" : "据点");
            ImGui::TextWrapped(
                en ? "Ask a merchant about bounties [F]. Claim the camp and return to the same "
                     "merchant to choose Collect bounty. Station troops for daily income."
                   : "面向商人按 F "
                     "询问悬赏。占领据点后，找原发单人谈悬赏，选择「领取赏金」。驻军每天获得收入"
                     "。");
            if (ImGui::BeginTable("camps", 5,
                                  ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(en ? "Camp (X, Z)" : "据点 (X, Z)");
                ImGui::TableSetupColumn(en ? "Raiders" : "匪徒");
                ImGui::TableSetupColumn(en ? "Control" : "归属");
                ImGui::TableSetupColumn(en ? "Bounty" : "悬赏");
                ImGui::TableSetupColumn(en ? "Contract" : "委托");
                ImGui::TableHeadersRow();
                for (auto const &camp : view.camps) {
                    auto const count = camp.defenders;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text("#%u   (%.0f, %.0f)", camp.party, camp.center.x, camp.center.y);
                    ImGui::TableNextColumn();
                    ImGui::Text("%u", count);
                    ImGui::TableNextColumn();
                    if (camp.ruler == actor.party_id)
                        ImGui::TextColored(accent, "%s", en ? "Your party" : "我方");
                    else if (camp.ruler)
                        ImGui::Text("%s",
                                    format_text(labels.character.party_id, camp.ruler).c_str());
                    else
                        ImGui::TextUnformatted(count ? (en ? "Raiders" : "匪帮")
                                                     : (en ? "Vacant" : "无人驻守"));
                    ImGui::TableNextColumn();
                    if (camp.reward)
                        ImGui::Text("%u", camp.reward);
                    ImGui::TableNextColumn();
                    if (camp.accepted)
                        ImGui::TextColored(accent, "%s", en ? "Accepted" : "已接取");
                    if (camp.claim == ActionResult::Done)
                        command(en ? "Claim" : "占领", Claim, camp.party);
                }
                ImGui::EndTable();
            }
            ImGui::SeparatorText(en ? "Within 4 m" : "附近 4 米");
            for (auto const &entry : view.nearby) {
                auto y = entry.id;
                auto const &other = world.character({y});
                auto const &report = entry.report;
                bool down = entry.wounded;
                if (!ImGui::CollapsingHeader(std::format("{}{}  Lv.{}  {:.0f} HP###near{}",
                                                         other.dead ? (en ? "Loot   " : "搜尸   ")
                                                         : down ? (en ? "Wounded   " : "重伤   ")
                                                                : "",
                                                         names.character(other), other.level,
                                                         other.health, y)
                                                 .c_str()))
                    continue;
                if (report) {
                    ImGui::Text(en ? "Trust %d" : "好感 %d", report->trust);
                    if (report->camp)
                        ImGui::Text(en ? "Heard of your victory at #%u" : "听说你攻下了 %u 号据点",
                                    report->camp);
                }
                if (entry.capture)
                    command(en ? "Capture" : "俘获", Capture, y);
                if (entry.tend)
                    command(en ? "Treat (-1 meal)" : "救治（便当 1）", Tend, y);
                for (auto const &[id, qty] : entry.items) {
                    if (entry.supply)
                        command(format_text(en ? "Give {}" : "交给队员 {}",
                                            labels.messages.item_name(id))
                                    .c_str(),
                                Supply, y, id);
                    else
                        command(format_text(en ? "Loot {} x{}" : "搜取 {} x{}",
                                            labels.messages.item_name(id), qty)
                                    .c_str(),
                                Loot, y, id);
                }
            }
        }
        else if (page_ == Page::Relations) {
            auto const &world = info.world;
            auto const &actor = world.player(info.player_id);

            auto const &state = world.relations;
            ImGui::TextWrapped("%s", guide.pages[5].c_str());
            for (auto crime : state.crimes)
                if (crime.offender == actor.keyid) {
                    ImGui::PushID(static_cast<int>(crime.faction));
                    show_text(debug_text.crimes,
                              text_.character.faction_name(world.factions.at(crime.faction)),
                              crime.assaults, crime.murders);
                    if (crime.sentence > 0)
                        show_text(debug_text.detained, crime.sentence);
                    if (crime.fine) {
                        show_text(debug_text.wanted, crime.fine);
                        ImGui::SameLine();
                        button(debug_text.pay.c_str(), PayFine, crime.faction);
                    }
                    ImGui::PopID();
                }
            for (auto d : state.duels)
                if (d.first == actor.keyid || d.second == actor.keyid) {
                    show_text(debug_text.dueling,
                              names.character(world.character(
                                  CharacterId{d.first == actor.keyid ? d.second : d.first})));
                    button(debug_text.yield.c_str(), Yield, 0);
                }
            for (auto g : state.grudges)
                if (g.target == actor.keyid)
                    show_text(debug_text.enemy,
                              names.character(world.character(CharacterId{g.holder})));
            ImGui::SeparatorText(debug_text.nearby.c_str());
            for (auto const &other : world.characters) {
                if (other.keyid == actor.keyid || other.dead ||
                    glm::distance(actor.pose.position(), other.pose.position()) > 4)
                    continue;
                ImGui::PushID(static_cast<int>(other.keyid));
                ImGui::TextUnformatted(names.character(other).c_str());
                if (std::ranges::contains(state.guards, other.keyid)) {
                    ImGui::SameLine();
                    ImGui::TextColored(accent, "%s", guide.guard.c_str());
                }
                button(debug_text.duel.c_str(), Duel, other.keyid);
                ImGui::SameLine();
                bool const grievance = state.resents(actor.keyid, other.keyid);
                button(grievance ? debug_text.forgive.c_str() : debug_text.grudge.c_str(),
                       grievance ? Forgive : Grudge, other.keyid);
                if (other.bag.quantity_of(game::wood.keyid)) {
                    button(debug_text.trade.c_str(), Trade, other.keyid);
                }
                ImGui::PopID();
            }
        }
        else if (page_ == Page::Factions) {
            auto const &world = info.world;
            auto const &actor = world.player(info.player_id);
            auto const &party = world.party(actor.party_id);
            auto const &state = world.relations;
            if (party.leader() != CharacterId{actor.keyid})
                ImGui::TextDisabled("%s",
                                    guide.result[std::to_underlying(ActionResult::Leader)].c_str());
            for (auto const &[id, name] : world.factions) {
                if (id == party.faction())
                    continue;
                auto const relation = state.relation(party.faction(), id);
                auto const status =
                    relation.status == DiplomaticStatus::War        ? debug_text.war.c_str()
                    : relation.status == DiplomaticStatus::Alliance ? debug_text.alliance.c_str()
                    : relation.status == DiplomaticStatus::Truce    ? debug_text.truce.c_str()
                                                                    : debug_text.peace.c_str();
                ImGui::PushID(static_cast<int>(id));
                if (ImGui::TreeNode("faction", "%s | %s | %+d",
                                    text_.character.faction_name(name).c_str(), status,
                                    relation.opinion)) {
                    ImGui::BeginDisabled(party.leader() != CharacterId{actor.keyid});
                    button(debug_text.declare.c_str(), War, id);
                    ImGui::SameLine();
                    button(debug_text.truce.c_str(), Truce, id);
                    button(debug_text.peace.c_str(), Peace, id);
                    ImGui::SameLine();
                    button(debug_text.alliance.c_str(), Alliance, id);
                    button(debug_text.improve.c_str(), Improve, id);
                    ImGui::SameLine();
                    button(debug_text.insult.c_str(), Insult, id);
                    ImGui::EndDisabled();
                    bool const raiding = std::ranges::any_of(state.raids, [&](auto r) {
                        return r.raider == actor.keyid && r.faction == id;
                    });
                    button(raiding ? debug_text.stop.c_str() : debug_text.raid.c_str(),
                           raiding ? StopRaiding : Raid, id);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }

        else {
            auto const &controlled = info.world.player(info.player_id);
            ImGui::SetNextItemWidth(260.0F * ui_scale());
            if (ImGui::BeginCombo((text_.character.control + "###control").c_str(),
                                  labels.messages.names().character(controlled).c_str())) {
                // Stable roster slots keep the row under the cursor on LOD changes.
                ImGuiListClipper rows;
                rows.Begin(static_cast<int>(info.world.character_count()));
                while (rows.Step())
                    for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                        auto const &candidate = info.world.character_at(i);
                        bool const occupied = candidate.keyid != controlled.keyid &&
                                              info.world.controlled({candidate.keyid});
                        ImGui::BeginDisabled(candidate.dead || occupied);
                        auto const label =
                            std::format("{}###{}", labels.messages.names().character(candidate),
                                        candidate.keyid);
                        if (ImGui::Selectable(label.c_str(), candidate.keyid == controlled.keyid))
                            actions.control_target = CharacterId{candidate.keyid};
                        ImGui::EndDisabled();
                    }
                ImGui::EndCombo();
            }
            auto available = ImGui::GetContentRegionAvail();
            available.x = std::max(720.0F * scale, available.x);
            float const gap = ImGui::GetStyle().ItemSpacing.x;
            float const left = (available.x - gap * 2) * 0.34F;
            float const middle = (available.x - gap * 2) * 0.28F;
            float const right = available.x - gap * 2 - left - middle;
            float const top = std::clamp(available.y * 0.29F, 150.0F * scale, 210.0F * scale);
            float const bottom =
                std::max(240.0F * scale, available.y - top - ImGui::GetStyle().ItemSpacing.y);
            auto const previous_character = selected_character_;
            auto const *person =
                party_info(labels, info, {left, top}, selected_party_, selected_character_);
            if (previous_character != selected_character_) {
                selected_resource_.reset();
                inventory_order_.clear();
                selected_slot_ = -1;
                slot_position_ = slot_target_ = 0;
            }
            ImGui::SameLine();
            character_details(labels, *person, {middle, top});
            ImGui::SameLine();
            character_stats(labels, info.world, *person, {right, top});
            auto const previous_resource = selected_resource_;
            auto const *resource = inventory_panel(
                labels, *person, {left, bottom}, inventory_category_, selected_resource_,
                inventory_order_, inventory_search_,
                info.world.player(info.player_id).keyid == person->keyid && !person->dead,
                pending_drop_, actions.drop);
            if (!resource)
                preview_item_ = false;
            if (resource && previous_resource != selected_resource_) {
                preview_item_ = true;
                preview_yaw_ = -20;
                preview_zoom_ = 1;
                if (auto const found = info.world.definitions->equipments.find(resource->keyid);
                    found != info.world.definitions->equipments.end())
                    selected_slot_ = static_cast<int>(found->second.type());
                else if (auto const found = info.world.definitions->weapons.find(resource->keyid);
                         found != info.world.definitions->weapons.end())
                    selected_slot_ = 4;
                if (selected_slot_ >= 0)
                    slot_target_ = static_cast<float>(selected_slot_);
            }
            ImGui::SameLine();
            if (draw_character_preview(labels, *person, resource, preview_item_, {middle, bottom},
                                       info.character_preview_texture, preview_yaw_, preview_zoom_))
                character_preview_ = CharacterPreviewRequest{
                    CharacterId{person->keyid}, preview_yaw_, preview_zoom_,
                    preview_item_ && resource ? std::optional{resource->keyid} : std::nullopt};
            ImGui::SameLine();
            equipment_details(labels, *person, {right, bottom}, resource, selected_slot_,
                              slot_position_, slot_target_, info, actions);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);
}

} // namespace lc1

namespace lc1 {

std::optional<CharacterPreviewRequest> GameUi::character_preview() const
{
    return character_preview_;
}

bool GameUi::gameplay_enabled() const
{
    return state_ == State::InGame && !save_open_ && !load_open_ && !player_info_opened_ &&
           !map_.open();
}

TravelMap const &GameUi::map() const
{
    return map_;
}

void GameUi::open_load()
{
    load_open_ = true;
    save_open_ = false;
}

void GameUi::saved()
{
    save_open_ = false;
}

void GameUi::start_game()
{
    state_ = State::InGame;
}

void GameUi::set_save_status(SaveStatus status, std::string detail)
{
    save_status_ = status;
    save_detail_ = std::move(detail);
}

std::string GameUi::save_status() const
{
    auto const &t = text_.save;
    switch (save_status_) {
    case SaveStatus::Hint:
        return t.hint;
    case SaveStatus::Saved:
        return std::vformat(t.saved, std::make_format_args(save_detail_));
    case SaveStatus::SaveFailed:
        return std::vformat(t.save_failed, std::make_format_args(save_detail_));
    case SaveStatus::LoadFailed:
        return std::vformat(t.load_failed, std::make_format_args(save_detail_));
    case SaveStatus::ListFailed:
        return t.list_failed;
    }
    std::unreachable();
}

} // namespace lc1
