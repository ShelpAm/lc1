#include "lc1/game/ui/game-ui.hpp"

#include "lc1/game/party/party.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/resource.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "panel.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

namespace lc1 {
namespace {
void unavailable_button(char const *label, char const *reason)
{
    ImGui::BeginDisabled();
    ImGui::Button(label);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", reason);
}

struct PanelText {
    CharacterText const &character;
    InventoryText const &inventory;
    DialogPresentation const &messages;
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
    auto const oval = [=](float x, float y, float rx, float ry, ImU32 color, float angle = 0.F) {
        draw->AddEllipseFilled(p(x, y), {size * rx, size * ry}, color, angle);
    };
    constexpr auto steel = IM_COL32(174, 192, 201, 255);
    constexpr auto edge = IM_COL32(223, 232, 227, 255);
    constexpr auto leather = IM_COL32(143, 92, 51, 255);
    constexpr auto gold = IM_COL32(221, 177, 85, 255);
    constexpr auto wood = IM_COL32(196, 135, 73, 255);
    constexpr auto fleece = IM_COL32(239, 224, 190, 255);
    auto const arrow = [&](ImU32 feather, float base, float width, float neck) {
        line(.12F, .88F, .78F, .22F, wood, .052F);
        draw->AddQuadFilled(p(.15F, .69F), p(.32F, .52F), p(.32F, .65F), p(.15F, .82F), feather);
        draw->AddQuadFilled(p(.18F, .85F), p(.35F, .68F), p(.48F, .68F), p(.31F, .85F), feather);
        // Mirror the two faces of the head across the shaft (y = 1 - x).
        auto const tip = p(.89F, .11F);
        auto const socket = p(neck, 1 - neck);
        draw->AddTriangleFilled(tip, socket, p(base - width, 1 - base - width), edge);
        draw->AddTriangleFilled(tip, p(base + width, 1 - base + width), socket, steel);
    };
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
    case 7: // Iron ingot
        draw->AddQuadFilled(p(.21F, .46F), p(.61F, .24F), p(.78F, .33F), p(.39F, .56F), edge);
        draw->AddQuadFilled(p(.39F, .56F), p(.78F, .33F), p(.88F, .49F), p(.41F, .77F), steel);
        draw->AddQuadFilled(p(.21F, .46F), p(.39F, .56F), p(.41F, .77F), p(.12F, .62F),
                            IM_COL32(102, 122, 137, 255));
        break;
    case 9: {
        std::array points{p(.2F, .18F), p(.8F, .18F), p(.76F, .62F), p(.5F, .86F), p(.24F, .62F)};
        draw->AddConvexPolyFilled(points.data(), points.size(), steel);
        line(.5F, .2F, .5F, .78F, gold, .05F);
        line(.23F, .38F, .77F, .38F, gold, .05F);
        break;
    }
    case 10: // Grain sack
        draw->AddQuadFilled(p(.32F, .14F), p(.68F, .14F), p(.56F, .34F), p(.44F, .34F), gold);
        draw->PathLineTo(p(.6F, .3F));
        draw->PathBezierCubicCurveTo(p(.8F, .43F), p(.91F, .84F), p(.68F, .84F));
        draw->PathLineTo(p(.32F, .84F));
        draw->PathBezierCubicCurveTo(p(.09F, .84F), p(.2F, .43F), p(.4F, .3F));
        draw->PathFillConvex(gold);
        line(.35F, .3F, .65F, .3F, leather, .065F);
        line(.5F, .49F, .5F, .75F, leather);
        for (float y : {.5F, .61F}) {
            oval(.44F, y, .035F, .078F, leather, -.75F);
            oval(.56F, y, .035F, .078F, leather, .75F);
        }
        break;
    case 11: // Leaf-wrapped meal
        draw->AddRectFilled(p(.14F, .31F), p(.86F, .76F), IM_COL32(92, 130, 62, 255), size * .1F);
        draw->AddTriangleFilled(p(.15F, .37F), p(.85F, .37F), p(.5F, .65F),
                                IM_COL32(151, 173, 84, 255));
        line(.5F, .31F, .5F, .76F, fleece, .095F);
        oval(.4F, .26F, .13F, .055F, gold, .5F);
        oval(.6F, .26F, .13F, .055F, gold, -.5F);
        break;
    case 12:
        arrow(fleece, .7F, .12F, .66F);
        break;
    case 13: // Bodkin
        arrow(IM_COL32(97, 171, 183, 255), .61F, .065F, .54F);
        break;
    case 14: // Broadhead
        arrow(IM_COL32(201, 85, 59, 255), .6F, .2F, .69F);
        break;
    case 15: { // Lamb
        constexpr auto face = IM_COL32(126, 85, 63, 255);
        for (float x : {.29F, .6F})
            line(x, .55F, x, .84F, face, .085F);
        oval(.41F, .49F, .3F, .19F, fleece);
        for (float x : {.24F, .41F, .58F}) {
            oval(x, .39F, .12F, .13F, fleece);
            oval(x, .55F, .12F, .15F, fleece);
        }
        oval(.74F, .43F, .12F, .17F, face, -.42F);
        oval(.61F, .37F, .11F, .052F, face, -.32F);
        oval(.71F, .26F, .13F, .075F, fleece);
        draw->AddCircleFilled(p(.78F, .4F), .03F * size, edge);
        break;
    }
    case 16: // Bundled wool
        oval(.5F, .5F, .25F, .26F, fleece);
        for (float x : {.26F, .74F}) {
            oval(x, .43F, .15F, .15F, fleece);
            oval(x, .57F, .15F, .15F, fleece);
            line(x, .42F, x, .58F, IM_COL32(209, 187, 148, 255));
        }
        for (float x : {.34F, .66F})
            line(x, .29F, x, .71F, leather, .06F);
        break;
    case 17: // Folded cloth
        for (float y : {.62F, .46F, .3F}) {
            draw->AddRectFilled(p(.15F, y), p(.85F, y + .14F), IM_COL32(57, 136, 155, 255),
                                size * .065F);
            line(.25F, y + .07F, .84F, y + .07F, IM_COL32(32, 83, 109, 255));
            line(.69F, y, .69F, y + .14F, gold, .07F);
        }
        break;
    case 1010:
        line(.15F, .85F, .74F, .26F, leather, .055F);
        draw->AddTriangleFilled(p(.89F, .11F), p(.57F, .28F), p(.72F, .43F), steel);
        break;
    case 1011: // Shortbow
        line(.19F, .69F, .69F, .19F, edge, .03F);
        draw->AddBezierCubic(p(.19F, .69F), p(.56F, .79F), p(.79F, .56F), p(.69F, .19F), wood,
                             size * .085F);
        line(.53F, .66F, .66F, .53F, gold, .1F);
        break;
    case 1012: // Longbow
        line(.34F, .08F, .34F, .92F, edge, .03F);
        draw->AddBezierCubic(p(.34F, .08F), p(.72F, .3F), p(.72F, .7F), p(.34F, .92F), wood,
                             size * .065F);
        line(.62F, .41F, .62F, .59F, gold, .085F);
        break;
    case 1013: // Recurve bow
        line(.28F, .18F, .28F, .82F, edge, .03F);
        for (float side : {-1.F, 1.F}) {
            auto const tip = p(.41F, .5F + .39F * side);
            draw->AddBezierCubic(p(.66F, .5F), p(.66F, .5F + .28F * side),
                                 p(.04F, .5F + .2F * side), tip, wood, size * .07F);
            draw->AddCircleFilled(tip, size * .046F, gold);
        }
        line(.66F, .42F, .66F, .58F, gold, .09F);
        break;
    case 1014: // Crossbow
        line(.5F, .2F, .5F, .87F, leather, .15F);
        for (float x : {.1F, .9F})
            line(x, .43F, .5F, .67F, edge, .03F);
        draw->AddBezierCubic(p(.1F, .43F), p(.24F, .17F), p(.76F, .17F), p(.9F, .43F), steel,
                             size * .075F);
        line(.5F, .2F, .5F, .66F, gold, .045F);
        draw->AddTriangleFilled(p(.5F, .07F), p(.59F, .24F), p(.41F, .24F), edge);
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
    case 1007:
    case 1008:
        line(.18F, .85F, .68F, .2F, wood, .085F);
        line(.18F, .85F, .32F, .67F, leather, .1F);
        if (resource.keyid == game::axe.keyid) {
            draw->AddQuadFilled(p(.43F, .27F), p(.54F, .12F), p(.89F, .32F), p(.65F, .63F), steel);
            draw->AddQuadFilled(p(.82F, .28F), p(.89F, .32F), p(.65F, .63F), p(.61F, .56F), edge);
        }
        else {
            draw->PathLineTo(p(.22F, .14F));
            draw->PathBezierCubicCurveTo(p(.54F, .1F), p(.86F, .37F), p(.88F, .69F));
            draw->PathBezierCubicCurveTo(p(.73F, .49F), p(.55F, .3F), p(.36F, .21F));
            draw->PathFillConcave(steel);
        }
        draw->AddCircleFilled(p(.6F, .3F), size * .043F, leather);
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
    case 1001:
    case 1002:
    case 1003:
        line(0.31F, 0.73F, 0.74F, 0.23F, steel, 0.09F);
        draw->AddTriangleFilled(p(0.7F, 0.24F), p(0.8F, 0.16F), p(0.77F, 0.3F), edge);
        line(0.27F, 0.59F, 0.48F, 0.76F, gold, 0.06F);
        line(0.21F, 0.86F, 0.33F, 0.72F, leather, 0.07F);
        break;
    default:
        draw->PathLineTo(p(0.33F, 0.36F));
        draw->PathBezierCubicCurveTo(p(0.33F, 0.14F), p(0.67F, 0.14F), p(0.67F, 0.36F));
        draw->PathBezierCubicCurveTo(p(0.67F, 0.49F), p(0.5F, 0.48F), p(0.5F, 0.62F));
        draw->PathStroke(steel, size * 0.08F);
        draw->AddCircleFilled(p(0.5F, 0.77F), size * 0.05F, steel);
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
                if (ImGui::Button((labels.inventory.cancel + "###cancel").c_str())) {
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

} // namespace

void GameUi::inventory(GameUiContext const &info, GameUiActions &actions)
{
    auto const scale = ui_scale();
    PanelText const labels{text_.character, text_.inventory, info.presentation.dialogs(language_)};
    auto const &controlled = info.world.player(info.player_id);
    ImGui::SetNextItemWidth(260.0F * scale);
    if (ImGui::BeginCombo((text_.character.control + "###control").c_str(),
                          labels.messages.names().character(controlled).c_str())) {
        // Stable roster slots keep the row under the cursor on LOD changes.
        ImGuiListClipper rows;
        rows.Begin(static_cast<int>(info.world.character_count()));
        while (rows.Step())
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                auto const &candidate = info.world.character_at(i);
                bool const occupied =
                    candidate.keyid != controlled.keyid && info.world.controlled({candidate.keyid});
                ImGui::BeginDisabled(candidate.dead || occupied);
                auto const label = std::format(
                    "{}###{}", labels.messages.names().character(candidate), candidate.keyid);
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
    auto const *resource =
        inventory_panel(labels, *person, {left, bottom}, inventory_category_, selected_resource_,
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
    equipment_details(labels, *person, {right, bottom}, resource, selected_slot_, slot_position_,
                      slot_target_, info, actions);
}

std::optional<CharacterPreviewRequest> GameUi::character_preview() const
{
    return character_preview_;
}

} // namespace lc1
