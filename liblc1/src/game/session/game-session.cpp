#include "lc1/game/session/game-session.hpp"
#include "lc1/error.hpp"
#include "lc1/game/actions.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <ranges>
#include <spdlog/spdlog.h>

namespace lc1 {
namespace {
std::string slot_name(std::filesystem::path const &directory)
{
    auto const utf8 = directory.filename().u8string();
    return {utf8.begin(), utf8.end()};
}
} // namespace

GameSession::GameSession(Device const &device, std::filesystem::path const &asset_root,
                         std::filesystem::path const &presentation_root, GameSimulation &simulation,
                         std::filesystem::path const &save_directory, OutputSettings output,
                         Window *window, PlayerId player, CloudSettings &clouds,
                         std::filesystem::path const &ui_settings_file)
    : window_(window), clouds_(&clouds),
      input_router_(default_game_bindings(), GameInputContext::Gameplay), simulation_(&simulation),
      connection_(simulation.connect(player)), snapshot_(*simulation_->snapshot()),
      world_presentation_(device, asset_root, presentation_root, simulation_->continent(),
                          snapshot_, output, player, simulation_->dialog_catalog()),
      player_view_(simulation_->continent(),
                   snapshot_.player(connection_.player_id()).pose.position()),
      music_(world_presentation_.audio_context()), ui_(ui_settings_file),
      save_directory_(std::filesystem::weakly_canonical(save_directory)),
      saves_root_(save_directory_.parent_path())
{
    if (!window_)
        throw Error("game session requires a window");

    // The engine leaves the layer off so tools and GPU tests keep their single HDR
    // image; the game is the scene that asks for it. Debug-panel edits persist across
    // reloads because the settings belong to the renderer, not to the session.
    clouds_->enabled = true;
    snapshot_.simulation_seconds =
        0; // Include the ticks spent loading the scene on the first frame.

    crouch_toggled_ = snapshot_.player(connection_.player_id()).crouch_amount > 0;
    refresh_saves();
    window_->set_cursor_captured(should_captures_cursor());
    update_title();

    spdlog::info("[world] {} regions, {} locations, {} roads; fixed oblique view",
                 simulation_->continent().regions().size(),
                 simulation_->continent().locations().size(),
                 simulation_->continent().roads().size());
}

void GameSession::update(float delta_seconds, InputState const &input_state,
                         std::uint64_t character_preview_texture)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0)
        throw Error("invalid session frame time");
    auto const previous_character = snapshot_.players.at(connection_.player_id()).character_id;
    auto const previous_seconds = snapshot_.simulation_seconds;
    auto const previous_position = snapshot_.player(connection_.player_id()).pose.position();
    auto const previous_tick = snapshot_.tick;
    snapshot_ = simulation_->presentation_snapshot();
    auto const game_delta = static_cast<float>(snapshot_.simulation_seconds - previous_seconds);
    if (snapshot_.players.at(connection_.player_id()).character_id != previous_character)
        crouch_toggled_ = snapshot_.player(connection_.player_id()).crouch_amount > 0;
    input_router_.update(input_state);

    auto &imgui_io = ImGui::GetIO();
    // B must also close the panel while ImGui owns keyboard focus, except in text fields.
    if (window_->focused() && !imgui_io.WantTextInput &&
        input_router_.active_context() == GameInputContext::Gameplay &&
        input_router_.pressed(GameAction::TogglePlayerInfo))
        ui_.toggle_player_info();
    // Esc opens the debug panel and menu over the game and closes them again. It works
    // while ImGui owns the keyboard, except inside a text field, so the key that opened
    // the overlay always closes it. Quitting is the menu's own button; nothing here
    // ends the session.
    if (window_->focused() && !imgui_io.WantTextInput &&
        input_router_.active_context() == GameInputContext::Gameplay &&
        input_router_.pressed(GameAction::ToggleMenu))
        ui_.toggle_menu();

    bool const controls_enabled = ui_.gameplay_enabled() && window_->focused() &&
                                  input_router_.active_context() == GameInputContext::Gameplay;
    bool const keyboard_enabled = controls_enabled && !imgui_io.WantCaptureKeyboard;
    bool const mouse_enabled = controls_enabled && !imgui_io.WantCaptureMouse;

    if (controls_enabled && !imgui_io.WantTextInput &&
        input_router_.pressed(GameAction::CommandMode))
        ui_.set_commanding(!ui_.commanding());
    if (ui_.commanding() &&
        (!controls_enabled ||
         previous_character != snapshot_.players.at(connection_.player_id()).character_id))
        ui_.set_commanding(false);
    player_view_.update_view_mode(
        {
            .toggle_view = keyboard_enabled && input_router_.pressed(GameAction::ToggleCameraView),
            .toggle_lock = keyboard_enabled && input_router_.pressed(GameAction::ToggleCameraLock),
            .recenter_held = keyboard_enabled && input_router_.held(GameAction::RecenterCamera),
        },
        snapshot_.player(connection_.player_id()).pose);
    bool const keyboard_save_requested =
        keyboard_enabled && input_router_.pressed(GameAction::SaveGame);

    if (keyboard_enabled && input_router_.pressed(GameAction::ToggleCrouch))
        crouch_toggled_ = !crouch_toggled_;

    player_view_.prepare_input(input_state.cursor_delta(), keyboard_enabled,
                               mouse_enabled && !ui_.commanding());
    auto controls =
        PlayerCharacterController::read_input(input_router_, player_view_.character_input());
    controls.crouch |= crouch_toggled_;
    auto const &actor = snapshot_.player(connection_.player_id());
    bool const directional_input =
        input_router_.held(GameAction::MoveLeft) != input_router_.held(GameAction::MoveRight) ||
        input_router_.held(GameAction::MoveForward) != input_router_.held(GameAction::MoveBackward);
    auto const displacement = actor.pose.position() - previous_position;
    if (!directional_input || !ui_.gameplay_enabled() || actor.keyid != previous_character.value ||
        displacement.x != 0 || displacement.z != 0)
        stationary_input_seconds_ = 0;
    else {
        auto const elapsed = stationary_input_seconds_;
        stationary_input_seconds_ += delta_seconds;
        if (elapsed < 0.5F && stationary_input_seconds_ >= 0.5F) {
            auto const &player = snapshot_.players.at(connection_.player_id());
            auto const speakers = std::ranges::count_if(snapshot_.characters, [&](auto const &c) {
                return c.speech && c.keyid != actor.keyid && c.dialog_partner != actor.keyid &&
                       glm::distance(c.pose.position(), actor.pose.position()) <= 16;
            });
            spdlog::warn(
                "[movement] stationary character={} position=({},{},{}) input=({},{}) focused={} "
                "capture={} keyboard={} tick={}->{} input_tick={} rate={} nearby_speakers={} "
                "dialog={} detained={} dead={} attack={} hit={} frame_ms={}",
                actor.keyid, previous_position.x, previous_position.y, previous_position.z,
                controls.movement.x, controls.movement.y, window_->focused(),
                imgui_io.WantCaptureKeyboard, keyboard_enabled, previous_tick, snapshot_.tick,
                player.input_tick, snapshot_.time_rate, speakers, player.dialog.has_value(),
                snapshot_.relations.detained(actor.keyid), actor.dead, actor.attack_progress,
                actor.reaction_time, delta_seconds * 1000);
        }
    }
    if (mouse_enabled)
        player_view_.update_pointer(delta_seconds, input_state, window_->window_size(),
                                    window_->hovered() && !window_->cursor_captured());
    auto const &pose = snapshot_.player(connection_.player_id()).pose;
    // Only first person needs the animated eye mount. Resolve the other
    // cameras before selecting tree LODs, including zoom and unlocked pan.
    if (!player_view_.first_person())
        player_view_.update_camera(delta_seconds, pose, {}, snapshot_.trees, snapshot_.ore_nodes,
                                   &snapshot_.terrain);
    world_presentation_.update(
        game_delta,
        {
            .cycle_lighting = keyboard_enabled && input_router_.pressed(GameAction::CycleLighting),
            .exposure_steps =
                keyboard_enabled
                    ? static_cast<int>(input_router_.pressed(GameAction::IncreaseExposure)) -
                          static_cast<int>(input_router_.pressed(GameAction::DecreaseExposure))
                    : 0,
            .first_person = player_view_.first_person(),
            .map_focus = player_view_.map_focus(),
            .camera_position = player_view_.first_person() ? pose.eye_position()
                                                           : player_view_.camera().position(),
        });
    if (player_view_.first_person())
        player_view_.update_camera(delta_seconds, pose,
                                   world_presentation_.observer_eye_transform());
    controls.point_direction = player_view_.camera().forward();
    if (actor.ranged && player_view_.oblique()) {
        if (auto point = player_view_.ground_target(input_state.cursor(), window_->window_size(),
                                                    pose.position().y)) {
            auto const delta = *point + glm::vec3{0, 1.3F, 0} - pose.eye_position();
            if (glm::dot(delta, delta) > 0)
                controls.point_direction = glm::normalize(delta);
        }
    }
    world_presentation_.update_listener(player_view_.camera());

    if (keyboard_save_requested) {
        refresh_saves();
        ui_.open_save(slot_name(save_directory_));
    }
    if (keyboard_enabled && input_router_.pressed(GameAction::LoadGame)) {
        refresh_saves();
        ui_.open_load();
    }

    auto const current_save = slot_name(save_directory_);
    GameUiContext const context{
        .world = snapshot_,
        .player_id = connection_.player_id(),
        .presentation = world_presentation_,
        .player_view = player_view_,
        .window = *window_,
        .music = music_,
        .saves = saves_,
        .current_save = current_save,
        .debug_flight_speed = debug_flight_speed_,
        .clouds = clouds_,
        .fog = &world_presentation_.fog_settings(),
        .character_preview_texture = character_preview_texture,
    };
    auto const ui_actions = ui_.update(context);
    if (ui_actions.terrain_edit)
        simulation_->edit_terrain(*ui_actions.terrain_edit);
    if (ui_actions.debug_flight_speed)
        debug_flight_speed_ = *ui_actions.debug_flight_speed;
    controls.debug_flight_speed = debug_flight_speed_;
    controls.proportions = ui_actions.proportions;
    controls.social = ui_actions.social;
    if (ui_.commanding()) {
        controls.response_index = -1;
        controls.interact = false;
        ui_.command_panel(context, simulation_->continent(), input_router_, input_state.cursor(),
                          controls, keyboard_enabled, mouse_enabled);
    }
    connection_.submit(std::move(controls), ui_actions.equipment, ui_actions.drop);
    if (ui_actions.control_target)
        connection_.transfer_control(*ui_actions.control_target);
    if (ui_actions.start)
        ui_.start_game();
    quit_requested_ |= ui_actions.quit;
    if (ui_actions.time_rate)
        simulation_->set_time_rate(*ui_actions.time_rate);
    if (ui_actions.grass_density)
        world_presentation_.set_grass_density(*ui_actions.grass_density);
    if (ui_actions.volume)
        world_presentation_.set_volume(*ui_actions.volume);

    window_->set_cursor_captured(should_captures_cursor());

    if (ui_actions.refresh_saves)
        refresh_saves();
    if (ui_actions.save)
        request_save(*ui_actions.save);
    if (ui_actions.load) {
        try {
            load_request_ = Save::slot_directory(saves_root_, *ui_actions.load);
        }
        catch (Error const &error) {
            spdlog::error("[load] {}", error.diagnostic());
            load_failed(error.what());
        }
    }

    update_title();
}

void GameSession::update_title()
{
    auto const &hud = ui_.text().hud;
    auto const location = world_presentation_.location(hud);
    auto const title =
        format_text(hud.window, location.region, location.place,
                    world_presentation_.lighting_name(hud), world_presentation_.output().exposure);
    if (window_->set_title(title))
        spdlog::debug("[world] {}", title);
}

void GameSession::refresh_saves()
{
    try {
        saves_ = Save::slots(saves_root_);
    }
    catch (std::exception const &error) {
        spdlog::error("[save] cannot list saves: {}", error.what());
        ui_.set_save_status(GameUi::SaveStatus::ListFailed);
    }
}

void GameSession::request_save(std::string_view name)
{
    try {
        save_request_ = Save::slot_directory(saves_root_, name);
    }
    catch (Error const &error) {
        spdlog::error("[save] {}", error.diagnostic());
        save_failed(error.what());
    }
}

void GameSession::save_completed(std::filesystem::path directory)
{
    save_directory_ = std::move(directory);
    ui_.set_save_status(GameUi::SaveStatus::Saved, slot_name(save_directory_));
    ui_.saved();
    refresh_saves();
}

void GameSession::save_failed(std::string message)
{
    ui_.set_save_status(GameUi::SaveStatus::SaveFailed, std::move(message));
}

std::optional<std::filesystem::path> GameSession::take_save_request()
{
    return std::exchange(save_request_, std::nullopt);
}

} // namespace lc1

namespace lc1 {

void GameSession::release_controls()
{
    connection_.submit({});
}

void GameSession::set_aspect_ratio(float aspect_ratio)
{
    player_view_.set_aspect_ratio(aspect_ratio);
}

std::optional<std::filesystem::path> GameSession::take_load_request()
{
    return std::exchange(load_request_, std::nullopt);
}

void GameSession::resume_loaded()
{
    ui_.start_game();
}

void GameSession::load_failed(std::string message)
{
    ui_.set_save_status(GameUi::SaveStatus::LoadFailed, std::move(message));
}

bool GameSession::quit_requested() const
{
    return quit_requested_;
}

WorldSnapshot const &GameSession::world() const
{
    return snapshot_;
}

WorldPresentation const &GameSession::world_presentation() const
{
    return world_presentation_;
}

PlayerId GameSession::player_id() const
{
    return connection_.player_id();
}

PlayerView const &GameSession::player_view() const
{
    return player_view_;
}

GameUi const &GameSession::ui() const
{
    return ui_;
}

bool GameSession::should_captures_cursor() const
{
    return ui_.gameplay_enabled() && !ui_.commanding() && !player_view_.oblique();
}

} // namespace lc1
