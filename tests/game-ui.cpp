#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/actions.hpp"
#include "support/check.hpp"

#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace tests {
void language_settings()
{
    using namespace lc1;
    auto const file =
        std::filesystem::temp_directory_path() /
        std::format("lc1-ui-{}.yaml", std::chrono::steady_clock::now().time_since_epoch().count());
    std::ofstream{file} << "ui_scale: 1.75\n";
    GameUi ui{file};
    check(ui.language() == Language::English, "legacy settings use English");
    auto const menu = ui.text().menu.start;
    auto const graphics = ui.text().graphics.apply;
    auto const inventory = ui.text().inventory.title;
    auto const character = ui.text().character.title;
    auto const recovery = format_text(ui.text().hud.recovery, 37.0);
    auto const location = ui.text().hud.wilderness;
    ui.set_save_status(GameUi::SaveStatus::Saved, "村庄");
    auto const status = ui.save_status();
    ui.set_language(Language::SimplifiedChinese);
    check(ui.text().menu.start != menu && ui.text().graphics.apply != graphics,
          "switch menu and graphics together");
    auto const &t = ui.text();
    check(inventory != t.inventory.title && character != t.character.title &&
              location != t.hud.wilderness,
          "inventory, character and HUD switch together");
    auto const countdown = format_text(t.hud.recovery, 37.0);
    check(countdown != recovery && countdown.contains("37"),
          "localized ore countdown preserves remaining seconds");
    check(format_text(t.character.age, 35, 17).contains("17") &&
              format_text(t.inventory.stack, 2.25).contains("2.25"),
          "localized details preserve level and weight");
    check(t.character.faction_name("Custom faction") == "Custom faction",
          "unknown factions keep their names");
    check(ui.save_status() != status && ui.save_status().contains("村庄"),
          "retranslate feedback and preserve slot name");
    for (auto failure : {GameUi::SaveStatus::SaveFailed, GameUi::SaveStatus::LoadFailed}) {
        ui.set_save_status(failure, "slot {1}");
        auto const chinese = ui.save_status();
        ui.set_language(Language::English);
        check(chinese.contains("slot {1}") && ui.save_status().contains("slot {1}") &&
                  ui.save_status() != chinese,
              "localize failure messages without interpreting diagnostic text");
        ui.set_language(Language::SimplifiedChinese);
    }
    GameUi restored{file};
    check(restored.language() == Language::SimplifiedChinese, "restore language on restart");
    auto stream = std::ifstream{file};
    auto const contents = std::string{std::istreambuf_iterator<char>{stream}, {}};
    check(contents.contains("1.75"), "language change must preserve legacy scale");
    stream.close();
    restored.set_language(Language::English);
    check(GameUi{file}.language() == Language::English, "persist switch back to English");
    std::ofstream{file} << "ui_scale: 1.25\nlanguage: unknown\n";
    check(GameUi{file}.language() == Language::English,
          "unsupported language falls back to English");
    std::filesystem::remove(file);
}

void language_fallback()
{
    using namespace lc1;
    auto const root =
        std::filesystem::temp_directory_path() /
        std::format("lc1-locales-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    auto const locales = std::filesystem::path{"runtime/client/locales"};
    std::filesystem::create_directories(root / locales / "en-US");
    std::filesystem::create_directories(root / locales / "zh-CN");
    std::filesystem::copy_file(locales / "en-US/ui.yaml", root / locales / "en-US/ui.yaml");
    auto const previous = std::filesystem::current_path();
    std::filesystem::current_path(root);
    GameUi ui{{}};
    auto const title = ui.text().menu.title;
    ui.set_language(Language::SimplifiedChinese);
    check(ui.language() == Language::English && ui.text().menu.title == title,
          "missing locale falls back to English");
    std::ofstream{locales / "zh-CN/ui.yaml"} << "menu: {}\n";
    ui.set_language(Language::SimplifiedChinese);
    check(ui.language() == Language::English && ui.text().menu.title == title,
          "incomplete locale falls back to English");
    std::filesystem::current_path(previous);
    std::filesystem::remove_all(root);
}

void panel_input_gate()
{
    lc1::GameUi ui{{}};
    ui.toggle_player_info();
    ui.start_game();
    check(ui.gameplay_enabled(), "main menu cannot open the character panel");
    ui.toggle_player_info();
    check(!ui.gameplay_enabled(), "character panel suspends gameplay input");
    ui.toggle_player_info();
    check(ui.gameplay_enabled(), "closing the character panel restores gameplay input");
    ui.open_save("test");
    ui.toggle_player_info();
    ui.saved();
    check(ui.gameplay_enabled(), "save dialog prevents hidden character panel toggles");
    ui.open_load();
    check(!ui.gameplay_enabled(), "load dialog still blocks gameplay input");
}

void menu_overlay()
{
    lc1::GameUi ui{{}};
    // The game starts on the menu; Esc there closes the overlay instead of quitting.
    check(!ui.gameplay_enabled(), "the main menu suspends gameplay input");
    ui.toggle_menu();
    check(ui.gameplay_enabled(), "Esc over the main menu resumes the game");
    ui.toggle_menu();
    check(!ui.gameplay_enabled(), "Esc during play opens the overlay and releases the mouse");
    ui.toggle_menu();
    check(ui.gameplay_enabled(), "Esc closes the overlay again");
    // A panel opened during play does not survive into the overlay.
    ui.toggle_player_info();
    ui.toggle_menu();
    check(!ui.gameplay_enabled(), "the overlay keeps gameplay suspended");
    ui.toggle_menu();
    check(ui.gameplay_enabled(), "the overlay closes without leaving stale panels behind");
}

void quick_save_binding()
{
    using namespace lc1;
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    InputState input;
    input.on_key(Key::F6, true);
    input.on_key(Key::F9, true);
    router.update(input);
    check(!router.pressed(GameAction::QuickSave),
          "old save and load keys cannot overwrite a quick save");
    input.begin_frame();
    input.on_key(Key::F12, true);
    router.update(input);
    check(router.pressed(GameAction::QuickSave), "F12 triggers quick save");
    input.begin_frame();
    router.update(input);
    check(!router.pressed(GameAction::QuickSave), "holding F12 cannot repeat a save");
    router.push(GameInputContext::Ui);
    input.on_key(Key::F12, false);
    input.on_key(Key::F12, true);
    router.update(input);
    check(!router.pressed(GameAction::QuickSave), "menus suppress quick saves");
}

void panel_binding()
{
    lc1::GameInputRouter router{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    lc1::InputState input;
    input.on_key(lc1::Key::B, true);
    router.update(input);
    check(router.pressed(lc1::GameAction::TogglePlayerInfo), "B opens the character panel");
    input.begin_frame();
    router.update(input);
    check(!router.pressed(lc1::GameAction::TogglePlayerInfo), "holding B does not repeat toggles");
    router.push(lc1::GameInputContext::Ui);
    input.on_key(lc1::Key::B, false);
    input.on_key(lc1::Key::B, true);
    router.update(input);
    check(!router.pressed(lc1::GameAction::TogglePlayerInfo),
          "UI context suppresses gameplay bindings");
}
} // namespace tests
