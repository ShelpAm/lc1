#pragma once

#include "lc1/game/actions.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/session/game-client.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/vk/render/volumetric-clouds.hpp"
#include <string>

namespace lc1 {

// Application keeps the device and window alive until the
// session is destroyed, and waits for submitted GPU work before teardown.
class GameSession {
  public:
    // `clouds` is the renderer's live cloud configuration: the session enables the
    // layer for the game and the debug panel edits it. Application keeps it alive.
    GameSession(Device const &device, std::filesystem::path const &asset_root,
                std::filesystem::path const &presentation_root, GameClient client,
                OutputSettings output, Window *window, CloudSettings &clouds, GameUi ui);

    GameSession(GameSession const &) = delete;
    GameSession &operator=(GameSession const &) = delete;
    GameSession(GameSession &&) = delete;
    GameSession &operator=(GameSession &&) = delete;

    ~GameSession() = default;

    // Resolves actions once, submits value input and presents the latest completed tick.
    // Applies cursor capture directly through the borrowed Window after UI actions.
    void update(float delta_seconds, InputState const &input_state,
                std::uint64_t character_preview_texture);

    // Called when no drawable frame exists, so stale held controls cannot keep moving.
    void release_controls();

    void set_aspect_ratio(float aspect_ratio);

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
    GameClient client_;
    WorldSnapshot snapshot_;
    WorldPresentation world_presentation_;
    PlayerView player_view_;
    MusicBrowser music_;
    GameUi ui_;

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
