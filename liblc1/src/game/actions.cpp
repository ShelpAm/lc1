#include "lc1/game/actions.hpp"
#include <ranges>

namespace lc1 {

std::vector<GameBinding> default_game_bindings()
{
    std::vector<GameBinding> bindings{
        // NOLINTBEGIN
        {GameInputContext::Gameplay, GameAction::MoveForward, Key::W},
        {GameInputContext::Gameplay, GameAction::MoveForward, Key::Up},
        {GameInputContext::Gameplay, GameAction::MoveBackward, Key::S},
        {GameInputContext::Gameplay, GameAction::MoveBackward, Key::Down},
        {GameInputContext::Gameplay, GameAction::MoveLeft, Key::A},
        {GameInputContext::Gameplay, GameAction::MoveLeft, Key::Left},
        {GameInputContext::Gameplay, GameAction::MoveRight, Key::D},
        {GameInputContext::Gameplay, GameAction::MoveRight, Key::Right},
        {GameInputContext::Gameplay, GameAction::Walk, Key::LeftAlt},
        {GameInputContext::Gameplay, GameAction::Sprint, Key::LeftShift},
        {GameInputContext::Gameplay, GameAction::Crouch, Key::LeftControl},
        {GameInputContext::Gameplay, GameAction::ToggleCrouch, Key::C},
        {GameInputContext::Gameplay, GameAction::ToggleProne, Key::Z},
        {GameInputContext::Gameplay, GameAction::Crouch, Key::RightControl},
        {GameInputContext::Gameplay, GameAction::Jump, Key::Space},
        {GameInputContext::Gameplay, GameAction::ToggleDebugFlight, Key::P},
        {GameInputContext::Gameplay, GameAction::Nod, Key::F2},
        {GameInputContext::Gameplay, GameAction::FillSoil, Key::MouseRight},
        {GameInputContext::Gameplay, GameAction::SwingWeapon, Key::MouseLeft},
        {GameInputContext::Gameplay, GameAction::Point, Key::MouseLeft},
        {GameInputContext::Gameplay, GameAction::Interact, Key::F},
        {GameInputContext::Gameplay, GameAction::DialogResponse0, Key::Digit1},
        {GameInputContext::Gameplay, GameAction::DialogResponse1, Key::Digit2},
        {GameInputContext::Gameplay, GameAction::DialogResponse2, Key::Digit3},
        {GameInputContext::Gameplay, GameAction::DialogResponse3, Key::Digit4},
        {GameInputContext::Gameplay, GameAction::QuickSave, Key::F12},
        {GameInputContext::Gameplay, GameAction::TogglePlayerInfo, Key::B},
        {GameInputContext::Gameplay, GameAction::ToggleMenu, Key::Escape},
        {GameInputContext::Gameplay, GameAction::ToggleCameraView, Key::M},
        {GameInputContext::Gameplay, GameAction::ToggleCameraLock, Key::Y},
        {GameInputContext::Gameplay, GameAction::RecenterCamera, Key::Space},
        {GameInputContext::Gameplay, GameAction::CycleLighting, Key::F4},
        {GameInputContext::Gameplay, GameAction::IncreaseExposure, Key::PageUp},
        {GameInputContext::Gameplay, GameAction::DecreaseExposure, Key::PageDown},
        // NOLINTEND
    };
    bindings.push_back({GameInputContext::Gameplay, GameAction::CommandMode, Key::G});
    for (int i = 0; i < 10; ++i)
        bindings.push_back({GameInputContext::Gameplay,
                            static_cast<GameAction>(int(GameAction::Group0) + i),
                            static_cast<Key>(int(Key::Digit0) + i)});
    for (auto [action, key] :
         {std::pair{GameAction::MovementOrders, Key::F1},
          std::pair{GameAction::ShapeOrders, Key::F3}, std::pair{GameAction::BattleOrders, Key::F5},
          std::pair{GameAction::FireOrders, Key::F7},
          std::pair{GameAction::SpacingOrders, Key::F8}})
        bindings.push_back({GameInputContext::Gameplay, action, key});
    return bindings;
}

} // namespace lc1
