#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <imgui.h>

namespace lc1 {
void GameUi::construction_panel(GameUiContext const &info, Continent const &continent,
                                GameInputRouter const &router, glm::vec2 cursor, BuildKind kind,
                                unsigned turns, PlayerControls &controls)
{
    auto const &view = info.player_view;
    auto const &camera = view.camera();
    auto const &world = info.world;
    auto const &actor = world.player(info.player_id);
    auto const size = info.window.window_size();
    if (size.x <= 0 || size.y <= 0)
        return;
    auto *draw = ImGui::GetForegroundDrawList();
    if (!view.oblique()) {
        cursor = size * .5F;
        draw->AddCircle({cursor.x, cursor.y}, 5, IM_COL32(255, 239, 189, 230), 16, 2);
    }
    auto &input = controls.build.emplace();
    auto const start = camera.position();
    auto const end = start + view.screen_ray(cursor, size) * 512.F;
    BuildSite const *picked = nullptr;
    float best = 1;
    for (auto const &site : world.sites) {
        auto box = site.bounds();
        auto t = segment_box_fraction(start, end, box.min, box.max);
        if (t && *t < best) {
            best = *t;
            picked = &site;
        }
    }
    auto const &text = text_.construction;
    auto const feet = actor.pose.position();
    auto const cost = world.definitions->construction.cost(kind);
    BuildSite preview{0, actor.party_id, kind, 0, 0, 0, turns, cost};
    auto placement = Placement::OutOfReach;
    auto const point = view.ground_target(cursor, size, feet.y);
    WorldCollision collision{continent, world.trees, world.ore_nodes, &world.terrain};
    if (picked) {
        if (picked->party == actor.party_id) {
            input.site = picked->id;
            input.point = picked->position();
            input.hammer = controls.view.mouse_enabled && router.held(GameAction::PlaceOrHammer) &&
                           !picked->complete();
            if (controls.view.keyboard_enabled && router.pressed(GameAction::Dismantle))
                input.action = BuildAction::Remove;
            else if (controls.view.keyboard_enabled && router.pressed(GameAction::AssignBuilders))
                input.action = BuildAction::Assign;
            else if (controls.view.mouse_enabled && router.pressed(GameAction::DeliverMaterial))
                input.action = BuildAction::Deliver;
            else if (controls.view.keyboard_enabled && router.pressed(GameAction::TakeStoredItem))
                input.action = BuildAction::Take;
        }
    }
    else if (point) {
        auto snap = [&](float v) {
            return router.held(GameAction::SnapBlueprint) ? std::round(v * 2.F) * .5F : v;
        };
        preview.x = snap(point->x);
        preview.z = snap(point->z);
        preview.y = point->y;
        placement = check_placement(preview, feet, collision, world.sites);
        if (placement == Placement::Ready && controls.view.mouse_enabled &&
            router.pressed(GameAction::PlaceOrHammer)) {
            input = {.action = BuildAction::Place,
                     .kind = kind,
                     .turns = turns,
                     .point = preview.position()};
        }
    }
    auto const &site = picked ? *picked : preview;
    if (picked || (point && placement != Placement::OutOfReach)) {
        auto box = site.bounds();
        auto const tint = picked                          ? IM_COL32(248, 195, 110, 235)
                          : placement == Placement::Ready ? IM_COL32(96, 232, 196, 230)
                                                          : IM_COL32(255, 110, 84, 235);
        std::array<ImVec2, 8> corners;
        bool visible = true;
        for (unsigned i = 0; i < 8; ++i) {
            auto p = glm::mix(box.min, box.max, glm::bvec3{bool(i & 1), bool(i & 2), bool(i & 4)});
            auto clip = camera.view_projection_matrix() * glm::vec4{p, 1};
            if (clip.w <= 0) {
                visible = false;
                break;
            }
            corners[i] = {size.x * (1 + clip.x / clip.w) * .5F,
                          size.y * (1 - clip.y / clip.w) * .5F};
        }
        if (visible) {
            if (!picked) {
                for (auto quad : std::array{std::array{0, 1, 5, 4}, std::array{0, 1, 3, 2},
                                            std::array{1, 5, 7, 3}, std::array{5, 4, 6, 7},
                                            std::array{4, 0, 2, 6}, std::array{2, 3, 7, 6}})
                    draw->AddQuadFilled(corners[quad[0]], corners[quad[1]], corners[quad[2]],
                                        corners[quad[3]],
                                        (tint & 0xffffff) | IM_COL32(0, 0, 0, 32));
            }
            for (unsigned i = 0; i < 8; ++i)
                for (auto edge : {1U, 2U, 4U})
                    if (!(i & edge))
                        draw->AddLine(corners[i], corners[i | edge], tint, 1.7F);
        }
    }
    ImGui::SetNextWindowPos({size.x * .5F, size.y * .77F}, ImGuiCond_Always, {.5F, .5F});
    ImGui::SetNextWindowBgAlpha(.92F);
    ImGui::Begin("###construction", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextColored({1, .81F, .48F, 1}, "%s",
                       text.names[static_cast<unsigned>(site.kind)].c_str());
    ImGui::SameLine();
    if (!picked) {
        ImGui::TextUnformatted(format_text(text.plan, cost.wood, cost.seconds).c_str());
        ImGui::TextUnformatted(text.placement[static_cast<unsigned>(placement)].c_str());
    }
    else if (!input.site)
        ImGui::TextUnformatted(text.other.c_str());
    else if (!site.reachable(actor.pose.eye_position(), collision))
        ImGui::TextUnformatted(text.approach.c_str());
    else {
        if (!site.complete()) {
            ImGui::TextUnformatted(format_text(text.supplies, site.delivered, site.cost.wood,
                                               site.cost.seconds - site.work, site.helpers.size())
                                       .c_str());
            ImGui::ProgressBar(site.work / site.cost.seconds, {-1, 0});
            if (site.work >= site.work_limit())
                ImGui::TextColored({1, .65F, .4F, 1}, "%s", text.missing.c_str());
            else if (std::ranges::any_of(world.characters,
                                         [&](auto const &person) {
                                             return !person.dead &&
                                                    site.covers(person.pose.position(),
                                                                person.pose.body);
                                         }) ||
                     (world.campaign &&
                      std::ranges::any_of(world.campaign->horses, [&](auto const &horse) {
                          return !horse.dead() && site.covers(horse.position(), Horse::body);
                      })))
                ImGui::TextColored({1, .65F, .4F, 1}, "%s", text.clear_site.c_str());
            ImGui::TextUnformatted(text.work.c_str());
        }
        else if (site.kind == BuildKind::Chest) {
            std::vector<unsigned> available;
            for (auto *item : game::resources)
                if (actor.bag.quantity_of(item->keyid) ||
                    std::ranges::contains(site.contents, item->keyid))
                    available.push_back(item->keyid);
            if (available.empty())
                ImGui::TextUnformatted(text.empty_chest.c_str());
            else {
                auto current = std::ranges::find(available, chest_item_);
                if (current != available.end() && controls.view.keyboard_enabled &&
                    router.pressed(GameAction::NextStoredItem))
                    ++current;
                input.item = chest_item_ =
                    current == available.end() ? available.front() : *current;
                auto const &name = info.presentation.dialogs(language_).item_name(input.item);
                ImGui::TextUnformatted(format_text(text.chest, name,
                                                   actor.bag.quantity_of(input.item),
                                                   std::ranges::count(site.contents, input.item),
                                                   site.contents.size(), BuildSite::chest_capacity)
                                           .c_str());
                ImGui::TextUnformatted(text.storage.c_str());
            }
        }
        ImGui::TextUnformatted((site.contents.empty() ? text.remove : text.occupied).c_str());
    }
    ImGui::TextDisabled("%s", text.tools.c_str());
    ImGui::End();
}
} // namespace lc1
