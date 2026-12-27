#include "lc1/game/ui/game-ui.hpp"

#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/text/text-layout.hpp"
#include "lc1/text/utf8.hpp"
#include "panel.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <ranges>
#include <utility>

namespace lc1 {
bool DialogReveal::update(CharacterId speaker, DialogLine const &line, std::string speech,
                          float delta_seconds, bool advance_pressed, float auto_advance_seconds)
{
    Turn turn{speaker,
              line.dialog_id,
              line.node_id,
              line.choice_id,
              line.bounty ? line.bounty->camp : 0,
              line.bounty ? line.bounty->status : DialogBounty::Status::Offered,
              line.shortage};
    bool const changed = turn_ != turn;
    if (changed) {
        turn_ = std::move(turn);
        visible_ = 0;
        elapsed_ = 0;
    }
    if (changed || speech_ != speech) {
        speech_ = std::move(speech);
        reveal_times_.clear();
        float time = 0;
        for (auto const c : text::decode_utf8(speech_)) {
            reveal_times_.push_back(time);
            if (std::u32string_view{U"。！？…!?.\n"}.contains(c))
                time += .24F;
            else if (std::u32string_view{U"，、；：,;:"}.contains(c))
                time += .13F;
            else
                time += c < 128 ? .023F : .06F;
        }
        // A timed response should finish early enough to read before the next turn.
        if (auto_advance_seconds > 0 && time > 0)
            for (auto &at : reveal_times_)
                at *= std::min(.6F, .6F * auto_advance_seconds / time);
    }
    if (line.instant)
        visible_ = std::string_view::npos;
    if (complete())
        return true;
    if (!changed)
        elapsed_ += delta_seconds;
    visible_ = static_cast<std::size_t>(std::ranges::upper_bound(reveal_times_, elapsed_) -
                                        reveal_times_.begin());
    if (advance_pressed || visible_ == reveal_times_.size())
        visible_ = std::string_view::npos;
    return false;
}

bool GameUi::update_dialog(WorldSnapshot const &world, PlayerId observer,
                           WorldPresentation const &presentation, float delta_seconds,
                           bool advance_pressed)
{
    auto const &dialog = world.players.at(observer).dialog;
    if (!dialog) {
        dialog_reveal_ = {};
        return true;
    }
    auto const &line = *world.character(dialog->speaker).speech;
    auto const &messages = presentation.dialogs(language_);
    auto const duration = dialog->responses.empty() ? messages.line_seconds() / world.time_rate : 0;
    return dialog_reveal_.update(dialog->speaker, line, messages.speech(line), delta_seconds,
                                 advance_pressed, duration);
}

std::optional<glm::vec2> GameUi::combat_direction(CharacterSnapshot const &actor,
                                                  WorldDefinitions const &definitions) const
{
    if (!gameplay_enabled() || commanding() || actor.dead)
        return {};
    if (actor.guard) {
        if (show_guard_direction_)
            return combat::guard_axis(*actor.guard);
        return {};
    }
    if (!show_attack_direction_ || actor.attack_progress >= 1 || actor.ranged ||
        actor.hammer_phase ||
        (actor.main_hand &&
         definitions.weapons.at(*actor.main_hand).action() == WeaponAction::DigTerrain))
        return {};

    // Show the attacker's own starting side, not the opposing guard.
    switch (actor.attack_direction) {
    case AttackDirection::Left:
        return glm::vec2{-1, 0};
    case AttackDirection::Right:
        return glm::vec2{1, 0};
    case AttackDirection::Overhead:
        return glm::vec2{0, 1};
    case AttackDirection::Thrust:
        return glm::vec2{0, -1};
    }
    std::unreachable();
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
    auto add_hud = [&](std::string message, glm::vec3 color = glm::vec3{1.F}) {
        if (message.empty())
            return;
        float const available = y < runtime_top + metrics.height
                                    ? std::max(1.F, width - metrics.width - margin)
                                    : width;
        labels.push_back({.text = std::move(message),
                          .position = {margin, y},
                          .line_height = hud_height,
                          .max_width = available,
                          .color = color});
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
    if (auto const *nearest = world.nearest_defense(position)) {
        auto const &alert = *nearest;
        auto const distance = glm::length(glm::vec2{position.x - alert.x, position.z - alert.z});
        std::string_view name = alert.party == character.party_id ? hud.own_camp : hud.nearby_camp;
        if (alert.town) {
            auto const &continent = presentation.continent();
            auto const &town = *continent.location(LocationId{alert.town});
            name = hud.place(continent.identity().id, "location", town);
        }
        auto const &phase = hud.defense_phase[std::to_underlying(alert.phase) - 1];
        add_hud(format_text(hud.defense, name, distance, phase), {1.F, .7F, .32F});
        if (alert.phase == DefensePhase::Investigate) {
            if (alert.suspect == character.keyid && alert.warned)
                add_hud(hud.warned, {1.F, .44F, .26F});
        }
        else
            add_hud(format_text(hud.defense_stock, alert.guards, alert.grain, alert.arrows,
                                alert.stone, alert.repaired));
    }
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
                messages.names().character(world.character(*player.interaction_target)));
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
        float const dialog_width = std::min(width, 760.F * scale);
        float height = 0;
        auto add_line = [&](std::string message, float line_height, glm::vec3 color) {
            auto const size = text::measure_text(atlas, message, line_height, dialog_width);
            labels.push_back({.text = std::move(message),
                              .position = {w * .5F, height},
                              .line_height = line_height,
                              .max_width = dialog_width,
                              .center_x = true,
                              .color = color,
                              .shadow_offset = 1.25F * scale});
            height += size.height;
            return size.width;
        };
        bool const mine = dialog->speaker == player.character_id;
        add_line(messages.names().character(speaker), response_height,
                 mine ? glm::vec3{.36F, .76F, 1.F} : glm::vec3{1.F, .68F, .26F});
        height += 3.F * scale;
        add_line(dialog_reveal_.speech(), speech_height, glm::vec3{1.F});
        labels.back().visible_codepoints = dialog_reveal_.visible_codepoints();

        // Reserve the full answer block so the speech stays put as choices appear.
        auto const answers = labels.size();
        float answer_width = 0;
        height += 8.F * scale;
        for (auto const &[index, response] :
             std::views::zip(std::views::iota(0), dialog->responses)) {
            bool const enabled =
                dialog->response_enabled.empty() || dialog->response_enabled[index];
            auto const size =
                add_line(std::format("{}. {}", index + 1, messages.response(line, response)),
                         response_height, enabled ? glm::vec3{.80F, .89F, 1.F} : glm::vec3{.45F});
            answer_width = std::max(answer_width, size);
            height += 2.F * scale;
        }
        if (!dialog_reveal_.complete())
            labels.resize(answers);
        for (auto &answer : std::span{labels}.subspan(answers)) {
            answer.center_x = false;
            answer.position.x -= answer_width * .5F;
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

} // namespace lc1
