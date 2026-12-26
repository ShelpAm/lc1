#pragma once

#include "lc1/game/player/drop-request.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/ui/translations.hpp"
#include "lc1/game/ui/travel-map.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/vk/render/text-pass.hpp"
#include "lc1/vk/render/volumetric-clouds.hpp"
#include "lc1/vk/resources/gpu-font.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <span>

namespace lc1 {
class MusicBrowser;
class WorldNames;
struct FogSettings;
class PlayerView;
class WorldPresentation;
struct GameLocation;

struct GameUiContext {
    WorldSnapshot const &world;
    PlayerId player_id;
    WorldPresentation const &presentation;
    PlayerView const &player_view;
    Window const &window;
    MusicBrowser &music;
    std::span<std::string const> saves;
    std::string_view current_save;
    float debug_flight_speed = 1;
    // Live renderer configuration; null when the caller does not render clouds.
    CloudSettings *clouds = nullptr;
    FogSettings *fog = nullptr;
    std::uint64_t character_preview_texture = 0;
};

struct GameUiActions {
    std::optional<std::string> save;
    std::optional<std::string> load;
    bool refresh_saves = false;
    bool start = false;
    bool quit = false;
    std::optional<float> volume;
    std::optional<float> time_rate;
    std::optional<int> grass_density;
    std::optional<float> debug_flight_speed;
    std::optional<TerrainEdit> terrain_edit;
    std::optional<EquipmentRequest> equipment;
    std::optional<DropRequest> drop;
    std::optional<CharacterId> control_target;
    std::optional<ProportionsRequest> proportions;
    std::optional<SocialRequest> social{};
};

struct CharacterPreviewRequest {
    CharacterId character;
    float yaw;
    float zoom;
    std::optional<std::uint32_t> resource;
};

class GameUi {
  public:
    explicit GameUi(std::filesystem::path settings_file, bool local_host = true);
    // In-memory session with supplied UI text and no persisted settings.
    GameUi(Language language, Translations text);

    GameUiActions choose_character(WorldSnapshot const &world, WorldNames const &names,
                                   std::optional<CharacterId> pending);
    GameUiActions update(GameUiContext const &context);

    bool gameplay_enabled() const;

    TravelMap const &map() const;

    bool settings_open() const { return state_ == State::InSettings; }

    std::optional<CharacterPreviewRequest> character_preview() const;

    static constexpr std::string_view quick_save_slot = "quicksave";
    void open_save(std::string_view name);

    void open_load();

    void saved();

    void start_game();

    enum class Page { Character, Relations, Factions, Guide, Campaign, Journal };
    void toggle_player_info(Page page = Page::Character);
    void panel_keys(GameInputRouter const &router);

    bool commanding() const { return quick_ || details_; }

    bool command_overlay() const { return commanding() || orders_open_; }

    InputModes input_modes() const
    {
        return {.modal = save_open_ || load_open_,
                .menu = state_ != State::InGame,
                .inventory = player_info_opened_,
                .map = map_.open(),
                .orders = orders_open_,
                .command = details_};
    }

    bool command_details() const { return details_; }

    unsigned command_group() const { return group_; }

    void select_soldiers(Party const &party, std::vector<std::uint32_t> members);

    void command_keys(GameInputRouter const &router, std::span<Formation const> groups,
                      glm::vec3 position, glm::vec3 heading, PlayerControls &controls,
                      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    void set_commanding(bool enabled)
    {
        hold_start_.reset();
        picking_point_ = false;
        quick_ = false;
        pointer_.reset();
        details_ = enabled;
        orders_open_ = false;
        selection_start_.reset();
        line_start_.reset();
        selected_soldiers_.clear();
        selection_.reset();
        group_ = 0;
    }

    void construction_panel(GameUiContext const &info, Continent const &continent,
                            GameInputRouter const &router, glm::vec2 cursor, BuildKind kind,
                            unsigned turns, PlayerControls &controls);
    void command_panel(GameUiContext const &info, Continent const &continent,
                       GameInputRouter const &router, glm::vec2 cursor, PlayerControls &controls,
                       bool mouse, glm::vec2 delta = {});

    // Esc: opens the debug panel and menu over the running game, and closes them again.
    // While they are open gameplay input stops and the cursor is released in every view
    // mode, because gameplay_enabled() is false.
    void toggle_menu();

    enum class SaveStatus { Hint, Saved, SaveFailed, LoadFailed, ListFailed };
    void set_save_status(SaveStatus status, std::string detail = {});
    std::string save_status() const;

    Language language() const { return language_; }

    Translations const &text() const { return text_; }

    void set_language(Language language);

    std::vector<ScreenTextItem> screen_labels(WorldSnapshot const &world, PlayerId observer,
                                              WorldPresentation const &presentation,
                                              FrameExtent extent) const;

  private:
    bool quick_ = false;
    std::optional<glm::vec2> pointer_;
    unsigned group_ = 0;
    std::vector<std::uint32_t> selected_soldiers_;
    std::optional<Formation> selection_;
    std::optional<glm::vec2> selection_start_, line_start_;
    std::optional<std::chrono::steady_clock::time_point> hold_start_;
    bool picking_point_ = false;
    int command_page_ = 0;
    bool details_ = false, orders_open_ = false;

    struct CommandOption {
        std::string label;
        FormationRequest request;
        bool enabled = true;
    };

    std::vector<CommandOption> command_options(std::span<Formation const> groups,
                                               glm::vec3 position, glm::vec3 heading) const;
    void select_group(unsigned number, std::span<Formation const> groups);
    Formation const *command_target(std::span<Formation const> groups) const;
    void send_command(PlayerControls &controls, FormationRequest request) const;

    void gameplay_feedback(GameUiContext const &info);
    void player_info(GameUiContext const &info, GameUiActions &actions);
    void journal(GameUiContext const &info);
    void load_language(Language language);
    void persist_settings() const;

    enum class State { MainMenu, InSettings, InGame };
    std::filesystem::path settings_file_;
    bool local_host_ = true;
    State state_ = State::MainMenu;
    float ui_scale_ = 1.3F;
    float volume_ = 50.0F;
    float brush_radius_ = 0.75F;
    float brush_distance_ = 1.5F;
    float brush_height_ = 0;
    float brush_power_ = 5;
    Language language_ = Language::English;
    Translations text_;
    SaveStatus save_status_ = SaveStatus::Hint;
    std::string save_detail_;
    std::array<char, 129> save_name_{};
    bool save_open_ = false;
    bool load_open_ = false;
    TravelMap map_;
    bool player_info_opened_ = false;
    Page page_ = Page::Character;
    std::array<char, 96> character_search_{};
    std::optional<std::size_t> selected_quest_;
    std::array<char, 96> guide_search_{};
    unsigned topic_ = 0;
    std::uint32_t chest_item_ = 0;
    std::uint32_t observer_ = 0;
    float last_health_ = 0, notice_seconds_ = 0, hit_seconds_ = 0;
    bool detained_ = false;
    std::string notice_;
    std::vector<Crime> last_crimes_;
    std::map<std::uint32_t, unsigned> last_items_;
    std::map<std::uint32_t, int> last_opinions_;
    std::optional<std::uint32_t> selected_party_;
    std::optional<CharacterId> selected_character_;
    std::optional<std::uint32_t> selected_resource_;
    std::optional<DropRequest> pending_drop_;
    std::array<char, 64> inventory_search_{};
    std::optional<CharacterPreviewRequest> character_preview_;
    float preview_yaw_ = -20;
    float preview_zoom_ = 1;
    bool preview_item_ = false;
    int inventory_category_ = 0;
    int selected_slot_ = -1;
    float slot_position_ = 0;
    float slot_target_ = 0;
    std::vector<std::uint32_t> inventory_order_;
};

} // namespace lc1
