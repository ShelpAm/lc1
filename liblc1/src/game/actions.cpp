#include "lc1/game/actions.hpp"
#include <ranges>
#include <rfl/enums.hpp>

namespace lc1 {

GameInputLayers active_input_contexts(InputModes m)
{
    using enum GameInputContext;
    GameInputLayers result;
    auto add = [&](GameInputContext c, InputPolicy policy = InputPolicy::Overlay) {
        result.entries[result.count++] = {c, policy};
    };
    if (!m.focused)
        add(Unfocused, InputPolicy::Exclusive);
    else if (m.text)
        add(TextInput, InputPolicy::Exclusive);
    else if (m.modal)
        add(Modal, InputPolicy::Exclusive);
    else if (m.menu)
        add(Menu, InputPolicy::Exclusive);
    else if (m.inventory)
        add(Inventory, InputPolicy::Exclusive);
    else if (m.map)
        add(Map, InputPolicy::Exclusive);
    else {
        if (m.dialog)
            add(Dialog);
        else {
            if (m.orders)
                add(FormationOrders);
            if (m.command)
                add(Command);
            else if (m.service)
                add(Service);
            else if (m.building)
                add(Building);
        }
        if (m.oblique)
            add(Oblique);
        add(Gameplay);
        add(Global);
    }
    return result;
}

GameInputRouter::GameInputRouter(std::span<GameBinding const> bindings,
                                 GameInputContext initial_context)
    : BasicInputRouter(bindings, initial_context)
{
    for (auto const &binding : bindings)
        if (binding.context == GameInputContext::Gameplay &&
            binding.action == GameAction::CommandMode)
            command_keys_.push_back(binding.key);
    // Enumerate reachable overlay combinations using the same priorities as gameplay.
    for (bool dialog : {false, true})
        for (bool command : {false, true})
            for (bool building : {false, true}) {
                auto layers = active_input_contexts({.dialog = dialog,
                                                     .service = !building,
                                                     .orders = true,
                                                     .command = command,
                                                     .oblique = true,
                                                     .building = building});
                std::array<GameBinding const *, key_count> seen{};
                for (auto layer : layers.view())
                    for (auto const &b : bindings) {
                        if (b.context != layer.context)
                            continue;
                        auto &prior = seen.at(std::size_t(b.key));
                        if (prior && prior->context != b.context && !prior->overrides)
                            throw Error("unmarked input conflict on {} between {} and {}",
                                        rfl::enum_to_string(b.key),
                                        rfl::enum_to_string(prior->context),
                                        rfl::enum_to_string(b.context));
                        prior = &b;
                    }
            }
}

void GameInputRouter::update_game(InputState const &input, InputModes modes, bool can_command,
                                  bool capture_mouse)
{
    // A mouse press in the same poll as G already belongs to the command layer.
    if (can_command && std::ranges::any_of(command_keys_, [&](Key key) {
            return input.down(key) && (input.pressed(key) || held(GameAction::CommandMode));
        }))
        modes.command = true;
    update(input, active_input_contexts(modes).view(), capture_mouse);
}

std::vector<GameBinding> default_game_bindings()
{
    using enum GameInputContext;
    std::vector<GameBinding> bindings{
        // NOLINTBEGIN
        {Gameplay, GameAction::MoveForward, Key::W},
        {Gameplay, GameAction::MoveForward, Key::Up},
        {Gameplay, GameAction::MoveBackward, Key::S},
        {Gameplay, GameAction::MoveBackward, Key::Down},
        {Gameplay, GameAction::MoveLeft, Key::A},
        {Gameplay, GameAction::MoveLeft, Key::Left},
        {Gameplay, GameAction::MoveRight, Key::D},
        {Gameplay, GameAction::MoveRight, Key::Right},
        {Gameplay, GameAction::ToggleConstruction, Key::V},
        {Building, GameAction::PlaceOrHammer, Key::MouseLeft, true},
        {Building, GameAction::DeliverMaterial, Key::MouseRight, true},
        {Building, GameAction::TakeStoredItem, Key::F, true},
        {Building, GameAction::NextBlueprint, Key::Q},
        {Building, GameAction::RotateBlueprint, Key::T},
        {Building, GameAction::SnapBlueprint, Key::L},
        {Building, GameAction::Dismantle, Key::X},
        {Building, GameAction::AssignBuilders, Key::J, true},
        {Building, GameAction::NextStoredItem, Key::K},
        {Gameplay, GameAction::ToggleWalk, Key::CapsLock},
        {Gameplay, GameAction::FreeLook, Key::LeftAlt},
        {Gameplay, GameAction::Sprint, Key::LeftShift},
        {Gameplay, GameAction::Crouch, Key::LeftControl},
        {Gameplay, GameAction::ToggleCrouch, Key::C},
        {Gameplay, GameAction::ToggleProne, Key::Z},
        {Gameplay, GameAction::Crouch, Key::RightControl},
        {Gameplay, GameAction::Jump, Key::Space},
        {Gameplay, GameAction::ToggleDebugFlight, Key::P},
        {Gameplay, GameAction::Nod, Key::N},
        {Gameplay, GameAction::SecondaryAction, Key::MouseRight},
        {Gameplay, GameAction::SwingWeapon, Key::MouseLeft},
        {Gameplay, GameAction::Interact, Key::F},
        {Gameplay, GameAction::Ride, Key::E},
        {Global, GameAction::QuickSave, Key::F12},
        {Gameplay, GameAction::ToggleMap, Key::O},
        {Map, GameAction::ToggleMap, Key::O},
        {Map, GameAction::ToggleMap, Key::Escape},
        {Map, GameAction::SwitchMapView, Key::Tab},
        {Map, GameAction::RecenterMap, Key::Space},
        {Gameplay, GameAction::ToggleGuide, Key::H},
        {Gameplay, GameAction::ToggleJournal, Key::J},
        {Gameplay, GameAction::ToggleRelations, Key::R},
        {Inventory, GameAction::ToggleGuide, Key::H},
        {Inventory, GameAction::ToggleJournal, Key::J},
        {Inventory, GameAction::ToggleRelations, Key::R},
        {Global, GameAction::TogglePlayerInfo, Key::B},
        {Global, GameAction::ToggleMenu, Key::Escape},
        {Gameplay, GameAction::ToggleCameraView, Key::M},
        {Gameplay, GameAction::ToggleCameraLock, Key::Y},
        {Oblique, GameAction::RecenterCamera, Key::Space, true},
        {Gameplay, GameAction::CycleLighting, Key::F10},
        {Gameplay, GameAction::IncreaseExposure, Key::PageUp},
        {Gameplay, GameAction::DecreaseExposure, Key::PageDown},
        // NOLINTEND
    };
    bindings.push_back({Gameplay, GameAction::CommandMode, Key::G});
    bindings.push_back({Gameplay, GameAction::ToggleCommandPanel, Key::Tab});
    bindings.push_back({FormationOrders, GameAction::CancelCommand, Key::Escape, true});
    bindings.push_back({Global, GameAction::ToggleInputDebug, Key::F11});
    bindings.push_back({Menu, GameAction::ToggleMenu, Key::Escape});
    bindings.push_back({Modal, GameAction::ToggleMenu, Key::Escape});
    bindings.push_back({Inventory, GameAction::TogglePlayerInfo, Key::B});
    bindings.push_back({Inventory, GameAction::ClosePlayerInfo, Key::Escape});
    bindings.push_back({Command, GameAction::CancelCommand, Key::Escape, true});
    bindings.push_back({Command, GameAction::SelectSoldiers, Key::MouseLeft, true});
    bindings.push_back({Command, GameAction::DeploySoldiers, Key::MouseRight, true});
    bindings.push_back({Command, GameAction::Block, Key::F, true});
    bindings.push_back({Dialog, GameAction::Interact, Key::Escape, true});
    for (auto key : {Key::MouseLeft, Key::MouseRight, Key::G, Key::Tab})
        bindings.push_back({Dialog, GameAction::Block, key, true});
    for (int i = 0; i < 10; ++i) {
        auto key = static_cast<Key>(int(Key::Digit0) + i);
        bindings.push_back({Gameplay, static_cast<GameAction>(int(GameAction::Group0) + i), key});
        auto const choice = i >= 1 && i <= std::ssize(dialog_responses) ? dialog_responses[i - 1]
                                                                        : GameAction::Block;
        bindings.push_back({Dialog, choice, key, true});
        if (i >= 1 && i <= 4)
            bindings.push_back({Service, choice, key, true});
    }
    for (int i = 0; i <= int(GameAction::Order8) - int(GameAction::Order1); ++i) {
        auto key = static_cast<Key>(int(Key::F1) + i);
        if (i < 4 || key == Key::F6) {
            auto page = key == Key::F6
                            ? GameAction::SpacingOrders
                            : static_cast<GameAction>(int(GameAction::MovementOrders) + i);
            bindings.push_back({Gameplay, page, key});
            bindings.push_back({Dialog, GameAction::Block, key, true});
        }
        bindings.push_back(
            {FormationOrders, static_cast<GameAction>(int(GameAction::Order1) + i), key, true});
    }
    return bindings;
}

} // namespace lc1
