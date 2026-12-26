#pragma once

#include "lc1/platform/input.hpp"

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <vector>

namespace lc1 {

// Gameplay action vocabulary. This is the game-side mapping layer: lc1/platform/input.hpp owns
// raw device state and the generic BasicInputRouter, while this header names the actions
// the game asks for and the contexts in which bindings resolve.
enum class GameAction : std::uint8_t {
    MoveForward,
    MoveBackward,
    MoveLeft,
    MoveRight,
    ToggleConstruction,
    PlaceOrHammer,
    DeliverMaterial,
    TakeStoredItem,
    NextBlueprint,
    RotateBlueprint,
    SnapBlueprint,
    Dismantle,
    AssignBuilders,
    NextStoredItem,
    ToggleWalk,
    FreeLook,
    Sprint,
    Crouch,
    ToggleCrouch,
    ToggleProne,
    Jump,
    ToggleDebugFlight,
    Nod,
    SwingWeapon,
    SecondaryAction,
    SelectSoldiers,
    DeploySoldiers,
    Block,
    CancelCommand,
    ToggleInputDebug,
    Interact,
    Ride,
    ToggleCameraView,
    CycleLighting,
    IncreaseExposure,
    DecreaseExposure,
    ToggleCameraLock,
    RecenterCamera,
    DialogResponse0,
    DialogResponse1,
    DialogResponse2,
    DialogResponse3,
    DialogResponse4,
    QuickSave,
    ToggleMap,
    SwitchMapView,
    RecenterMap,
    ToggleGuide,
    ToggleJournal,
    ToggleRelations,
    TogglePlayerInfo,
    ClosePlayerInfo,
    ToggleMenu,
    CommandMode,
    ToggleCommandPanel,
    Group0,
    Group1,
    Group2,
    Group3,
    Group4,
    Group5,
    Group6,
    Group7,
    Group8,
    Group9,
    MovementOrders,
    ShapeOrders,
    BattleOrders,
    FireOrders,
    SpacingOrders,
    Order1,
    Order2,
    Order3,
    Order4,
    Order5,
    Order6,
    Order7,
    Order8,
    Count,
};

inline constexpr std::size_t game_action_count = static_cast<std::size_t>(GameAction::Count);

inline constexpr std::array dialog_responses{
    GameAction::DialogResponse0, GameAction::DialogResponse1, GameAction::DialogResponse2,
    GameAction::DialogResponse3, GameAction::DialogResponse4};

template <typename ActionEnum, typename ContextEnum>
inline int response_index(BasicInputRouter<ActionEnum, ContextEnum> const &input_router)
{
    for (auto const [index, action] :
         std::ranges::views::zip(std::views::iota(0), dialog_responses)) {
        if (input_router.pressed(action))
            return index;
    }
    return -1;
}

// Lowest to highest priority. Exclusive contexts do not inherit lower bindings.
enum class GameInputContext : std::uint8_t {
    Global,
    Gameplay,
    Oblique,
    Building,
    Command,
    FormationOrders,
    Dialog,
    Service,
    Map,
    Inventory,
    Menu,
    Modal,
    TextInput,
    Unfocused,
    Count
};
using GameInputLayer = InputLayer<GameInputContext>;

struct InputModes {
    bool focused = true, text = false, modal = false, menu = false, inventory = false, map = false;
    bool dialog = false, service = false, orders = false, command = false, oblique = false,
         building = false;
};

struct GameInputLayers {
    std::array<GameInputLayer, std::size_t(GameInputContext::Count)> entries{};
    std::size_t count = 0;

    std::span<GameInputLayer const> view() const { return {entries.data(), count}; }
};

GameInputLayers active_input_contexts(InputModes modes);

using GameBinding = BasicBinding<GameAction, GameInputContext>;

class GameInputRouter final : public BasicInputRouter<GameAction, GameInputContext> {
  public:
    GameInputRouter(std::span<GameBinding const> bindings, GameInputContext initial_context);
    void update_game(InputState const &input, InputModes modes, bool can_command,
                     bool capture_mouse);

  private:
    std::vector<Key> command_keys_;
};

std::vector<GameBinding> default_game_bindings();

} // namespace lc1
