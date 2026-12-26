#pragma once

#include "lc1/game/actions.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/session/game-client.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/vk/render/volumetric-clouds.hpp"
#include <memory>

namespace lc1 {

// Local host actions never travel through the player's connection.
struct HostRequests {
    std::optional<std::string> save;
    std::optional<std::string> load;
    bool refresh_saves = false;
    std::optional<float> time_rate;
    std::optional<TerrainEdit> terrain_edit;
};

// Application keeps the device, window, content and client backend alive until the
// session is destroyed, and waits for submitted GPU work before teardown.
class GameSession {
  public:
    // `clouds` is the renderer's live cloud configuration: the session enables the
    // layer for the game and the debug panel edits it. Application keeps it alive.
    GameSession(Device const &device, std::filesystem::path const &asset_root,
                std::filesystem::path const &presentation_root, std::unique_ptr<GameClient> client,
                Continent const &continent, DialogCatalog const &dialogs, std::string current_save,
                OutputSettings output, Window *window, CloudSettings &clouds,
                std::filesystem::path const &ui_settings_file);

    GameSession(GameSession const &) = delete;
    GameSession &operator=(GameSession const &) = delete;
    GameSession(GameSession &&) = delete;
    GameSession &operator=(GameSession &&) = delete;

    ~GameSession() = default;

    // Resolves actions once, submits value input and presents the latest completed tick.
    // Applies cursor capture directly through the borrowed Window after UI actions.
    [[nodiscard]] HostRequests update(float delta_seconds, InputState const &input_state,
                                      std::uint64_t character_preview_texture);

    // Called when no drawable frame exists, so stale held controls cannot keep moving.
    void release_controls();

    void set_aspect_ratio(float aspect_ratio);

    void set_saves(std::vector<std::string> names);
    void save_list_failed();
    void save_completed(std::string name);
    void save_failed(std::string message);

    void resume_loaded();

    void load_failed(std::string message);

    bool quit_requested() const;

    // Main-thread views. World snapshot contents are replaced on the next update().
    WorldSnapshot const &world() const;

    WorldPresentation const &world_presentation() const;

    PlayerView const &player_view() const;
    PlayerId player_id() const;

    GameUi const &ui() const;

  private:
    void update_title();
    bool should_captures_cursor() const;

    Window *window_;        // Required non-null borrow; Application's Window outlives this.
    CloudSettings *clouds_; // Required non-null borrow of the renderer's settings.
    GameInputRouter input_router_;
    bool input_debug_ = false;
    std::string last_input_;
    // Owners precede borrowers: presentation reads the local snapshot, music borrows the audio
    // context.
    std::unique_ptr<GameClient> client_;
    Continent const *continent_; // Non-null, immutable content outlives the session.
    WorldSnapshot snapshot_;
    WorldPresentation world_presentation_;
    PlayerView player_view_;
    MusicBrowser music_;
    GameUi ui_;

    std::string current_save_;
    std::vector<std::string> saves_;

    float stationary_input_seconds_ = 0;
    float debug_flight_speed_ = 8;
    bool building_ = false;
    BuildKind blueprint_ = BuildKind::Chest;
    unsigned turns_ = 0;
    bool walking_ = false;
    bool crouch_toggled_ = false;
    bool quit_requested_ = false;
};

} // namespace lc1
