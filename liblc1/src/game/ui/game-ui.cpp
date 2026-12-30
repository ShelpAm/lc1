#include "lc1/game/ui/game-ui.hpp"

#include "lc1/error.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/resource.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/text/utf8.hpp"
#include "panel.hpp"
#include <algorithm>
#include <array>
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

namespace {
constexpr float minimum_ui_scale = 1.0F;
constexpr float maximum_ui_scale = 2.0F;

struct UiSettingsFile {
    float ui_scale;
    std::optional<std::string> language;
    std::optional<bool> show_attack_direction;
    std::optional<bool> show_guard_direction;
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

GameUi::GameUi(std::filesystem::path settings_file) : settings_file_(std::move(settings_file))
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
            show_attack_direction_ =
                settings->show_attack_direction.value_or(show_attack_direction_);
            show_guard_direction_ = settings->show_guard_direction.value_or(show_guard_direction_);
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
                                    .language = language_ == Language::English ? "en-US" : "zh-CN",
                                    .show_attack_direction = show_attack_direction_,
                                    .show_guard_direction = show_guard_direction_},
                     stream);
    if (!stream)
        spdlog::warn("[ui] failed while writing {}", settings_file_.string());
}

void GameUi::toggle_menu()
{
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
        auto const &actor = info.world.player(info.player_id);
        gameplay_feedback(info);
        if (auto axis = combat_direction(actor, *info.world.definitions)) {
            auto const center = ImGui::GetMainViewport()->GetCenter();
            auto point = [&](float forward, float side) {
                return ImVec2{center.x + ui_scale_ * (forward * axis->x + side * axis->y),
                              center.y + ui_scale_ * (side * axis->x - forward * axis->y)};
            };
            ImVec2 const chevron[]{point(14, -7), point(20, 0), point(14, 7)};
            auto *draw = ImGui::GetForegroundDrawList();
            draw->AddPolyline(chevron, 3, IM_COL32(25, 25, 25, 220), 5 * ui_scale_);
            auto const color =
                actor.guard ? IM_COL32(255, 245, 215, 255) : IM_COL32(255, 187, 85, 255);
            draw->AddPolyline(chevron, 3, color, 2 * ui_scale_);
        }
        if (actor.ranged && !actor.dead && !info.player_view.oblique() && !commanding()) {
            auto const &camera = info.player_view.camera();
            // Project the launch direction from the actual origin, including the third-person
            // offset.
            auto const sight = actor.pose.eye_position() +
                               (actor.bow_draw ? actor.bow_aim : camera.forward()) * 12.F;
            auto const clip = camera.view_projection_matrix() * glm::vec4{sight, 1};
            if (clip.w > 0) {
                auto const *viewport = ImGui::GetMainViewport();
                ImVec2 const center{
                    viewport->Pos.x + viewport->Size.x * (1 + clip.x / clip.w) * .5F,
                    viewport->Pos.y + viewport->Size.y * (1 - clip.y / clip.w) * .5F};
                auto *draw = ImGui::GetForegroundDrawList();
                auto const radius = (10 - 5 * actor.bow_draw.value_or(0)) * ui_scale_;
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
        if (ImGui::Checkbox(
                (text_.settings.show_attack_direction + "###show_attack_direction").c_str(),
                &show_attack_direction_))
            persist_settings();
        if (ImGui::Checkbox(
                (text_.settings.show_guard_direction + "###show_guard_direction").c_str(),
                &show_guard_direction_))
            persist_settings();
        if (ImGui::Button((text_.settings.back + "###settings_back").c_str()))
            state_ = State::MainMenu;
        ImGui::End();
        break;
    }
    case State::InGame:
        break;
    }
    if (player_info_opened_)
        player_info(info, actions);

    return actions;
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
    if (state_ != State::InGame)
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
    auto const &title = page_ == Page::Journal     ? text_.journal.title
                        : page_ == Page::Campaign  ? text_.campaign.title
                        : page_ == Page::Guide     ? text_.guide.title
                        : page_ == Page::Relations ? text_.debug.relations
                        : page_ == Page::Factions  ? text_.guide.factions
                                                   : text_.character.title;
    if (ImGui::Begin((title + "###character_inventory").c_str(), &player_info_opened_,
                     ImGuiWindowFlags_HorizontalScrollbar)) {
        auto const &guide = text_.guide;
        auto const &debug_text = text_.debug;
        auto const &names = info.presentation.dialogs(language_).names();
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
            tab(Page::Campaign, text_.campaign.title);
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
        else if (page_ == Page::Campaign && info.world.campaign)
            campaign_panel(info, actions);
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
        else
            inventory(info, actions);
    }
    ImGui::End();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);
}

bool GameUi::gameplay_enabled() const
{
    return state_ == State::InGame && !player_info_opened_ && !map_.open();
}

TravelMap const &GameUi::map() const
{
    return map_;
}

void GameUi::start_game()
{
    state_ = State::InGame;
}

} // namespace lc1
