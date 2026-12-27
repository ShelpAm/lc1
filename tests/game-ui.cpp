#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/ui/travel-map.hpp"
#include "support/check.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace tests {
void dialog_reveal()
{
    using namespace lc1;
    DialogReveal reveal;
    DialogLine line{};
    line.dialog_id = "test";
    line.node_id = "news";
    auto const npc = CharacterId{2};
    auto spoken = std::string{"路上，出了点事。\n约 1 分钟前。"};
    check(!reveal.update(npc, line, spoken, 0, false, 0) && !reveal.complete() &&
              reveal.visible_codepoints() == 1,
          "the first Chinese character appears while answers remain unavailable");
    auto const delay_to_next = [&] {
        auto const before = reveal.visible_codepoints();
        int steps = 0;
        while (reveal.visible_codepoints() == before && steps < 1000) {
            reveal.update(npc, line, spoken, .005F, false, 0);
            ++steps;
        }
        check(reveal.visible_codepoints() > before, "reading progresses without input");
        return steps;
    };
    auto const ordinary = delay_to_next();
    delay_to_next();
    check(delay_to_next() > ordinary, "a comma pauses longer than a character");
    auto const before = reveal.visible_codepoints();
    spoken = "路上，出了点事。\n约 2 分钟前。";
    check(!reveal.update(npc, line, spoken, 0, false, 0) && reveal.visible_codepoints() == before,
          "a changing report updates the text without restarting the line");
    check(!reveal.update(npc, line, spoken, 0, true, 0) && reveal.complete() &&
              reveal.speech() == spoken,
          "skip finishes the line without also choosing an answer");
    check(reveal.update(npc, line, spoken, 0, false, 0), "a later input can select a response");

    line.choice_id = "ask";
    auto const reply = "Who did this, and where can I find them?";
    constexpr float interval = .5F;
    check(!reveal.update({1}, line, reply, 0, false, interval) && !reveal.complete(),
          "the player's selected reply starts a new turn");
    reveal.update({1}, line, reply, interval * .9F, false, interval);
    check(reveal.complete(), "even a long reply finishes before its automatic transition");

    line.choice_id.clear();
    line.bounty = DialogBounty{1, 2, 9, 0, 0};
    check(!reveal.update(npc, line, "First camp", 0, false, 0), "the merchant answers in turn");
    line.bounty->camp = 2;
    line.instant = true;
    check(reveal.update(npc, line, "Second camp", 0, false, 0) && reveal.complete(),
          "browsing a different offer never waits for another reading");
}

void combat_indicators()
{
    using namespace lc1;
    GameUi ui{Language::English, {}};
    ui.start_game();
    WorldDefinitions definitions;
    CharacterSnapshot actor{};
    auto direction = [&] { return ui.combat_direction(actor, definitions); };
    check(!direction(), "an idle character has no combat indicator");
    actor.attack_progress = .1F;
    actor.preparing_attack = true;
    for (auto [attack, axis] : {std::pair{AttackDirection::Left, glm::vec2{-1, 0}},
                                std::pair{AttackDirection::Right, glm::vec2{1, 0}},
                                std::pair{AttackDirection::Overhead, glm::vec2{0, 1}},
                                std::pair{AttackDirection::Thrust, glm::vec2{0, -1}}}) {
        actor.attack_direction = attack;
        check(direction() == axis, "windup shows the attacker's own starting direction");
    }
    actor.preparing_attack = false;
    actor.attack_progress = .5F;
    check(direction() == glm::vec2{0, -1}, "the attack indicator follows the committed strike");
    definitions.weapons.try_emplace(1, 1, WeaponProperty{0, 2}, ModelConfig{},
                                    WeaponAction::DigTerrain);
    actor.main_hand = 1;
    check(!direction(), "shovel strokes do not display a melee direction");
    actor.main_hand.reset();
    actor.attack_progress = 1;
    check(!direction(), "the last attack direction disappears after recovery");
    actor.guard = GuardDirection::Left;
    check(direction() == glm::vec2{-1, 0}, "guarding shows the defender's chosen side");
    ui.set_commanding(true);
    check(!direction(), "command mode hides combat directions");
    ui.set_commanding(false);
    ui.toggle_player_info();
    check(!direction(), "an open inventory hides combat directions");
}

void combat_indicator_settings()
{
    using namespace lc1;
    auto const file = std::filesystem::temp_directory_path() /
                      std::format("lc1-directions-{}.yaml",
                                  std::chrono::steady_clock::now().time_since_epoch().count());
    WorldDefinitions definitions;
    auto check_settings = [&](GameUi &ui, bool attack, bool guard) {
        ui.start_game();
        CharacterSnapshot actor{};
        actor.attack_progress = .25F;
        check(ui.combat_direction(actor, definitions).has_value() == attack,
              "attack direction preference");
        actor.attack_progress = 1;
        actor.guard = GuardDirection::Right;
        check(ui.combat_direction(actor, definitions).has_value() == guard,
              "guard direction preference");
    };
    std::ofstream{file} << "ui_scale: 1.75\n";
    GameUi legacy{file};
    check_settings(legacy, true, true);
    for (bool attack : {false, true}) {
        for (bool guard : {false, true}) {
            std::ofstream{file} << std::format(
                "ui_scale: 1.75\nshow_attack_direction: {}\nshow_guard_direction: {}\n", attack,
                guard);
            GameUi ui{file};
            check_settings(ui, attack, guard);
            ui.set_language(Language::SimplifiedChinese);
            GameUi restored{file};
            check_settings(restored, attack, guard);
        }
    }
    std::filesystem::remove(file);
}

void language_settings()
{
    using namespace lc1;
    auto const file =
        std::filesystem::temp_directory_path() /
        std::format("lc1-ui-{}.yaml", std::chrono::steady_clock::now().time_since_epoch().count());
    std::ofstream{file} << "ui_scale: 1.75\n";
    GameUi ui{file};
    check(ui.language() == Language::English, "legacy settings use English");
    ui.start_game();
    ui.toggle_player_info(GameUi::Page::Guide);
    check(!ui.gameplay_enabled() && ui.input_modes().inventory, "guide captures gameplay input");
    ui.toggle_player_info(GameUi::Page::Relations);
    check(!ui.gameplay_enabled(), "switching pages keeps input captured");
    ui.toggle_player_info(GameUi::Page::Relations);
    check(ui.gameplay_enabled(), "closing relations returns to gameplay");
    auto const guide = ui.text().guide.title;
    auto const map = ui.text().map;
    auto const menu = ui.text().menu.start;
    auto const graphics = ui.text().graphics.apply;
    auto const inventory = ui.text().inventory.title;
    auto const cancel = ui.text().inventory.cancel;
    auto const campaign = ui.text().campaign.title;
    auto const offer = format_text(ui.text().campaign.delivery, 13, 27);
    auto const character = ui.text().character.title;
    auto const recovery = format_text(ui.text().hud.recovery, 37.0);
    auto const location = ui.text().hud.wilderness;
    auto const check_construction = [](ConstructionText const &text) {
        auto const plan = format_text(text.plan, "Granite", 18, 44.F);
        auto const supplies = format_text(text.supplies, "Granite", 13, 18, 27.F, 2);
        auto const repair = format_text(text.repair, "Granite", 5, 12.F, 2);
        check(plan.contains("Granite") && plan.contains("18") && supplies.contains("Granite") &&
                  supplies.contains("13") && supplies.contains("18") &&
                  format_text(text.missing, "Granite").contains("Granite"),
              "construction displays the requested material and delivery progress");
        check(repair.contains("Granite") && repair.contains("5") && repair.contains("12") &&
                  format_text(text.durability, 63.F).contains("63"),
              "wall repairs display the missing material, work time and durability");
        check(format_text(text.guards, 27).contains("27") &&
                  format_text(text.tools, 3, build_kinds.size()).contains("3"),
              "posts show their guard count and builders see the selected blueprint number");
    };
    auto const construction = ui.text().construction;
    check_construction(construction);
    auto const phases = ui.text().hud.defense_phase;
    ui.set_language(Language::SimplifiedChinese);
    check(ui.text().menu.start != menu && ui.text().graphics.apply != graphics,
          "switch menu and graphics together");
    auto const &t = ui.text();
    check_construction(t.construction);
    for (auto kind : build_kinds) {
        auto const i = std::to_underlying(kind);
        check(!construction.names[i].empty() && !t.construction.names[i].empty() &&
                  construction.names[i] != t.construction.names[i],
              "every blueprint has a localized name");
    }
    for (std::size_t i = 0; i < phases.size(); ++i)
        check(!phases[i].empty() && !t.hud.defense_phase[i].empty() &&
                  phases[i] != t.hud.defense_phase[i],
              "the alarm and fallback notices follow the UI language");
    check(t.construction.open_gate != construction.open_gate &&
              t.construction.close_gate != construction.close_gate &&
              t.construction.open_gate != t.construction.close_gate &&
              t.construction.donate != t.construction.storage &&
              t.construction.station != t.construction.recall,
          "gate, donation and guard prompts distinguish the available actions");
    check(t.map.world != map.world && t.map.region != map.region && t.map.pin != map.pin,
          "map tabs and pins follow the UI language");
    for (auto const &[type, entry] : map.places) {
        auto const &translated = t.map.places.at(type);
        check(!entry.label.empty() && !entry.description.empty() && !translated.label.empty() &&
                  !translated.description.empty() && translated.label != entry.label &&
                  translated.description != entry.description,
              "each location type has a localized legend label and description");
    }
    check(inventory != t.inventory.title && character != t.character.title &&
              location != t.hud.wilderness,
          "inventory, character and HUD switch together");
    auto const translated_offer = format_text(t.campaign.delivery, 13, 27);
    check(
        t.inventory.cancel != cancel && t.campaign.title != campaign && offer != translated_offer &&
            offer.contains("13") && offer.contains("27") && translated_offer.contains("13") &&
            translated_offer.contains("27"),
        "switching language translates inventory and campaign actions without changing the quote");
    check(format_text(t.campaign.give, "item {1}").contains("item {1}"),
          "translated actions preserve literal braces in item names");
    check(t.guide.title != guide && format_text(t.guide.custody, "Test", 3.5F).contains("3.5"),
          "localized guide and remaining detention time");
    auto const countdown = format_text(t.hud.recovery, 37.0);
    check(countdown != recovery && countdown.contains("37"),
          "localized ore countdown preserves remaining seconds");
    check(format_text(t.character.age, 35, 17).contains("17") &&
              format_text(t.inventory.stack, 2.25).contains("2.25"),
          "localized details preserve level and weight");
    check(t.character.faction_name("Custom faction") == "Custom faction",
          "unknown factions keep their names");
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
    lc1::GameUi ui{lc1::Language::English, {}};
    ui.toggle_player_info();
    ui.start_game();
    check(ui.gameplay_enabled(), "main menu cannot open the character panel");
    ui.toggle_player_info();
    check(!ui.gameplay_enabled(), "character panel suspends gameplay input");
    ui.toggle_player_info();
    check(ui.gameplay_enabled(), "closing the character panel restores gameplay input");
}

void escape_closes_player_info()
{
    using namespace lc1;
    using enum GameUi::Page;
    GameUi ui{Language::English, {}};
    ui.start_game();
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    for (auto page : {Character, Relations, Factions, Guide, Journal, Campaign}) {
        ui.toggle_player_info(page);
        check(ui.input_modes().inventory, "player info is open before Escape");
        InputState input;
        input.on_key(Key::Escape, true);
        input.on_key(Key::Escape, false);
        router.update_game(input, ui.input_modes(), false, false);
        ui.panel_keys(router);
        check(ui.gameplay_enabled(), "Escape on any player info page returns directly to gameplay");
    }
}

void menu_overlay()
{
    lc1::GameUi ui{lc1::Language::English, {}};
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

void journal_navigation()
{
    using namespace lc1;
    GameUi ui{Language::English, {}};
    ui.start_game();
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    auto tap = [&](Key key) {
        InputState input;
        input.on_key(key, true);
        input.on_key(key, false);
        router.update_game(input, ui.input_modes(), false, false);
        ui.panel_keys(router);
    };

    tap(Key::J);
    check(ui.input_modes().inventory && !ui.gameplay_enabled(), "J opens the journal");
    tap(Key::B);
    check(ui.input_modes().inventory, "B switches from the journal to the character page");
    tap(Key::J);
    check(ui.input_modes().inventory, "J switches back to the journal");
    tap(Key::J);
    check(ui.gameplay_enabled(), "J closes the journal and restores gameplay");
    ui.toggle_player_info(GameUi::Page::Journal);
    tap(Key::J);
    check(ui.gameplay_enabled(), "J closes a journal opened from the panel tab");
}

void map_navigation()
{
    using namespace lc1;
    GameUi ui{Language::English, {}};
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    auto tap = [&](Key key) {
        InputState input;
        input.on_key(key, true);
        input.on_key(key, false);
        router.update_game(input, ui.input_modes(), true, false);
        ui.panel_keys(router);
    };

    tap(Key::M);
    check(!ui.map().open(), "the map cannot open over the main menu");
    ui.start_game();
    tap(Key::M);
    check(ui.map().open() && !ui.gameplay_enabled(), "M opens the map and releases gameplay input");
    bool const regional = ui.map().regional();
    tap(Key::Tab);
    check(ui.map().regional() != regional && !router.pressed(GameAction::ToggleCommandPanel),
          "Tab switches map views without opening commands");
    tap(Key::Tab);
    check(ui.map().regional() == regional, "Tab returns to the previous map view");
    if (ui.map().regional())
        tap(Key::Tab);
    tap(Key::Space);
    check(ui.map().regional() && !router.pressed(GameAction::Jump),
          "Space returns to the player's region without jumping");
    tap(Key::Escape);
    check(ui.gameplay_enabled() && !ui.map().open(), "Escape exits the map directly to play");
    tap(Key::M);
    tap(Key::M);
    check(ui.gameplay_enabled() && !ui.map().open(), "M also closes the map");
}

void map_input_capture()
{
    using namespace lc1;
    GameUi ui{Language::English, {}};
    ui.start_game();
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    InputState input;
    auto frame = [&] {
        router.update_game(input, ui.input_modes(), true, false);
        ui.panel_keys(router);
        input.begin_frame();
    };

    input.on_key(Key::MouseLeft, true);
    frame();
    check(router.held(GameAction::SwingWeapon),
          "the player starts an attack before opening the map");
    input.on_key(Key::M, true);
    frame();
    input.on_key(Key::W, true);
    input.on_key(Key::B, true);
    input.on_key(Key::O, true);
    frame();
    check(ui.map().open() && router.cancelled(GameAction::SwingWeapon) &&
              !router.pressed(GameAction::MoveForward) &&
              !router.pressed(GameAction::ToggleCameraView) && !ui.input_modes().inventory,
          "holding M keeps the map open and suppresses attacks, movement, camera and inventory");
    input.on_key(Key::Escape, true);
    frame();
    frame();
    check(ui.gameplay_enabled() && !router.held(GameAction::MoveForward) &&
              !router.held(GameAction::SwingWeapon),
          "keys held across the map do not resume movement or attacks on close");
}

namespace {
constexpr glm::vec2 viewport{1000, 600};
constexpr glm::vec2 indicator_cell{100, 60};
constexpr glm::vec2 north{0, -1};
} // namespace

void pin_cardinal_directions()
{
    std::array const pins{glm::vec2{10, 8}, glm::vec2{10, 40}, glm::vec2{-5, 20},
                          glm::vec2{40, 20}};
    auto const indicators = lc1::pin_indicators(pins, {10, 20}, north, viewport, indicator_cell);
    std::array<lc1::PinIndicator, 4> const expected{{
        {{500, 30}, {0, -1}, 12},
        {{500, 570}, {0, 1}, 20},
        {{50, 300}, {-1, 0}, 15},
        {{950, 300}, {1, 0}, 30},
    }};
    check(indicators.size() == pins.size(), "each pin has an indicator");
    for (std::size_t i = 0; i < pins.size(); ++i) {
        check(glm::distance(indicators[i].center, expected[i].center) < .001F &&
                  glm::distance(indicators[i].direction, expected[i].direction) < .001F &&
                  std::abs(indicators[i].distance - expected[i].distance) < .001F,
              "indicators report each pin's edge, bearing and distance in pin order");
    }
}

void pin_turn_and_movement()
{
    std::array const pins{glm::vec2{10, 0}};
    glm::vec2 const east{1, 0};
    auto const before = lc1::pin_indicators(pins, {}, north, viewport, indicator_cell).at(0);
    auto const turned = lc1::pin_indicators(pins, {}, east, viewport, indicator_cell).at(0);
    check(glm::distance(before.direction, glm::vec2{1, 0}) < .001F &&
              glm::distance(turned.direction, glm::vec2{0, -1}) < .001F &&
              turned.distance == before.distance,
          "turning toward an eastern pin moves its arrow from right to ahead at the same distance");
    auto const passed = lc1::pin_indicators(pins, {14, 0}, east, viewport, indicator_cell).at(0);
    check(glm::distance(passed.direction, glm::vec2{0, 1}) < .001F && passed.distance == 4,
          "passing the pin leaves it four metres behind");
}

void pin_viewport_aspect()
{
    std::array const pins{glm::vec2{3, -4}};
    auto const wide = lc1::pin_indicators(pins, {}, north, viewport, indicator_cell).at(0);
    auto const tall = lc1::pin_indicators(pins, {}, north, {580, 960}, indicator_cell).at(0);
    check(glm::distance(wide.center, glm::vec2{702.5F, 30}) < .001F &&
              glm::distance(tall.center, glm::vec2{530, 160}) < .001F,
          "the same diagonal meets the top of a wide display and the right of a tall display");
    for (auto const &arrow : {wide, tall})
        check(glm::distance(arrow.direction, glm::vec2{.6F, -.8F}) < .001F &&
                  std::abs(arrow.distance - 5) < .001F,
              "viewport shape preserves the unit bearing and ground distance");
}

void pin_separation()
{
    std::array const pins{glm::vec2{0, -1500}, glm::vec2{0, -32}};
    auto const arrows = lc1::pin_indicators(pins, {}, north, viewport, indicator_cell);
    check(arrows.size() == 2 && arrows[0].distance == 1500 && arrows[1].distance == 32,
          "a shared bearing keeps both distances in pin order");
    for (auto const &arrow : arrows)
        check(glm::distance(arrow.direction, glm::vec2{0, -1}) < .001F &&
                  std::abs(arrow.center.y - 30) < .001F && arrow.center.x >= 50 &&
                  arrow.center.x <= 950,
              "separated indicators stay on the top edge and point forward");
    check(std::abs(arrows[0].center.x - arrows[1].center.x) >= indicator_cell.x,
          "two labels with the same bearing have room for both cells");
}

void pin_arrival()
{
    glm::vec2 const player{-7, 14};
    std::array const pins{player};
    auto const arrival = lc1::pin_indicators(pins, player, north, viewport, indicator_cell);
    check(arrival.size() == 1 && arrival[0].distance == 0 && arrival[0].direction == glm::vec2{},
          "an arrived pin stays visible at zero metres without a direction");
    auto const x = arrival[0].center.x, y = arrival[0].center.y;
    check(((x == 50 || x == 950) && y >= 30 && y <= 570) ||
              ((y == 30 || y == 570) && x >= 50 && x <= 950),
          "an arrived pin remains on the inset screen edge");
}

void construction_input()
{
    using namespace lc1;
    using enum GameAction;
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    InputState input;
    for (auto key : {Key::MouseLeft, Key::MouseRight, Key::F, Key::J})
        input.on_key(key, true);
    router.update_game(input, {.building = true}, false, false);
    check(router.pressed(PlaceOrHammer) && router.held(PlaceOrHammer) &&
              router.pressed(DeliverMaterial) && router.pressed(TakeStoredItem),
          "construction consumes placement, supply and the contextual F action");
    check(router.pressed(AssignBuilders) && !router.pressed(ToggleJournal),
          "J assigns workers or guards without opening the journal during construction");
    check(!router.pressed(SwingWeapon) && !router.pressed(SecondaryAction) &&
              !router.pressed(Interact),
          "building never attacks, edits terrain or enters dialog");
    input.begin_frame();
    router.update_game(input, {}, false, false);
    check(!router.held(SwingWeapon) && !router.held(SecondaryAction) && !router.held(PlaceOrHammer),
          "leaving construction while hammering does not start combat");
    input.begin_frame();
    input.on_key(Key::MouseLeft, false);
    router.update_game(input, {}, false, false);
    check(!router.released(SwingWeapon), "releasing a cancelled hammer cannot fire an arrow");
}

void input_contexts()
{
    using namespace lc1;
    using enum GameAction;
    GameInputRouter r{default_game_bindings(), GameInputContext::Gameplay};
    auto key = [&](Key k, InputModes modes) {
        InputState i;
        i.on_key(k, true);
        r.update(i, active_input_contexts(modes).view());
    };
    key(Key::Digit1, {.dialog = true, .command = true});
    check(r.pressed(DialogResponse0) && !r.pressed(Group1), "dialog owns digit before command");
    key(Key::Digit5, {.dialog = true, .service = true});
    check(response_index(r) == 4 && !r.pressed(Group5),
          "a fifth reply takes priority over group selection");
    key(Key::Digit5, {.service = true});
    check(response_index(r) == -1 && r.pressed(Group5),
          "service alone still leaves 5 for group selection");
    key(Key::Digit2, {.service = true});
    check(r.pressed(DialogResponse1) && !r.pressed(Group2), "service keeps choice keys");
    key(Key::Digit2, {.service = true, .command = true});
    check(!r.pressed(DialogResponse1) && r.pressed(Group2), "explicit command overrides trade");
    key(Key::Space, {.dialog = true, .oblique = true});
    check(r.pressed(AdvanceDialog) && !r.pressed(Jump) && !r.pressed(RecenterCamera),
          "advancing dialog neither jumps nor moves the camera");
    key(Key::Space, {.oblique = true});
    check(!r.pressed(Jump) && r.pressed(RecenterCamera), "oblique recenter does not jump");
    key(Key::Space, {});
    check(r.pressed(Jump) && !r.pressed(RecenterCamera), "normal space jumps");
    key(Key::MouseLeft, {.command = true});
    check(r.pressed(SelectSoldiers) && !r.pressed(SwingWeapon), "box select never attacks");
    key(Key::MouseRight, {.command = true});
    check(r.pressed(DeploySoldiers) && !r.pressed(SecondaryAction),
          "deployment never guards or fills soil");
    key(Key::Escape, {.dialog = true});
    check(r.pressed(Interact) && !r.pressed(ToggleMenu),
          "escape dismisses a dialog without opening menu");
    key(Key::B, {.inventory = true});
    check(r.pressed(TogglePlayerInfo), "inventory retains its close key");
    key(Key::B, {.text = true, .inventory = true});
    check(!r.pressed(TogglePlayerInfo), "typing owns shortcuts");
    key(Key::N, {});
    check(r.pressed(Nod), "N nods");
    key(Key::F10, {});
    check(r.pressed(CycleLighting), "F10 switches lighting");
    key(Key::F11, {});
    check(r.pressed(ToggleInputDebug), "F11 toggles routing debug");
    for (auto modes :
         {InputModes{.dialog = true}, InputModes{.inventory = true}, InputModes{.menu = true},
          InputModes{.map = true}, InputModes{.text = true}, InputModes{.focused = false}}) {
        key(Key::U, modes);
        check(!r.pressed(ToggleOutfit), "dialog, panels and focus loss block outfit changes");
    }
    auto const gameplay = active_input_contexts({});
    InputState outfit;
    outfit.on_key(Key::U, true);
    r.update(outfit, gameplay.view());
    check(r.pressed(ToggleOutfit), "U toggles the current character's outfit");
    outfit.begin_frame();
    r.update(outfit, gameplay.view());
    check(!r.pressed(ToggleOutfit), "holding U does not repeat the toggle");
    InputState click;
    click.on_key(Key::MouseLeft, true);
    r.update(click, gameplay.view());
    click.begin_frame();
    r.update(click, active_input_contexts({.inventory = true}).view());
    check(r.cancelled(SwingWeapon) && !r.released(SwingWeapon),
          "opening the backpack aborts a held draw");
    click.begin_frame();
    click.on_key(Key::MouseLeft, false);
    r.update(click, gameplay.view());
    check(!r.released(SwingWeapon), "returning to gameplay cannot release the cancelled arrow");
    auto rejects = [](GameBinding b) {
        auto bindings = default_game_bindings();
        bindings.push_back(b);
        try {
            GameInputRouter invalid{bindings, GameInputContext::Gameplay};
        }
        catch (Error const &) {
            return true;
        }
        return false;
    };
    check(rejects({GameInputContext::Gameplay, MoveForward, Key::W}), "reject duplicate rows");
    check(rejects({GameInputContext::Gameplay, Jump, Key::W}), "reject ambiguous local bindings");
    check(rejects({GameInputContext::Command, Jump, Key::W}), "reject unmarked overrides");
}

void selection_keys()
{
    using namespace lc1;
    GameUi ui{Language::English, {}};
    ui.start_game();
    GameInputRouter router{default_game_bindings(), GameInputContext::Gameplay};
    std::array groups{Formation{.number = 1, .members = {10, 11}}};
    PlayerControls controls;
    auto tap = [&](Key key) {
        InputState input;
        input.on_key(key, true);
        input.on_key(key, false);
        router.update(input, active_input_contexts(ui.input_modes()).view());
        ui.command_keys(router, groups, {}, {0, 0, -1}, controls);
    };
    auto const &orders = controls.formation_orders;
    Party party{1, 1};
    tap(Key::Digit1);
    ui.select_soldiers(party, {11, 12});
    tap(Key::F1);
    tap(Key::F2);
    check(orders.size() == 1 && orders.back().order == FormationOrder::Follow &&
              orders.back().members == std::vector<std::uint32_t>{11, 12} && !orders.back().number,
          "selection supersedes the previous numbered group");
    ui.select_soldiers(party, {});
    tap(Key::F1);
    tap(Key::F3);
    check(orders.size() == 1, "empty selection never issues an army order");
    tap(Key::Digit1);
    tap(Key::F1);
    tap(Key::F3);
    check(orders.size() == 2 && orders.back().number == 1 && orders.back().members.empty(),
          "number keys restore whole group commands");
}

void keyboard_orders()
{
    using namespace lc1;
    GameUi ui{lc1::Language::English, {}};
    ui.start_game();
    GameInputRouter r{default_game_bindings(), GameInputContext::Gameplay};
    std::array groups{Formation{.number = 1}, Formation{.number = 2}, Formation{.number = 3}};
    PlayerControls controls;
    auto tap = [&](Key key) {
        InputState i;
        i.on_key(key, true);
        i.on_key(key, false);
        r.update(i, active_input_contexts(ui.input_modes()).view());
        ui.command_keys(r, groups, {1, 0, 3}, {0, 0, -1}, controls);
    };
    InputState input;
    auto route = [&] {
        r.update_game(input, ui.input_modes(), true, false);
        ui.command_keys(r, groups, {1, 0, 3}, {0, 0, -1}, controls);
        input.begin_frame();
    };
    input.on_key(Key::Digit2, true);
    input.on_key(Key::MouseLeft, true);
    route();
    check(ui.command_group() == 2 && !ui.commanding() && r.pressed(GameAction::SwingWeapon),
          "selecting a group leaves combat active");
    input.on_key(Key::G, true);
    input.on_key(Key::MouseRight, true);
    route();
    check(ui.commanding() && !ui.command_details() && r.pressed(GameAction::DeploySoldiers) &&
              !r.pressed(GameAction::SecondaryAction) && r.cancelled(GameAction::SwingWeapon),
          "G takes mouse ownership on the press frame and cancels combat");
    input.on_key(Key::MouseLeft, false);
    route();
    check(!r.released(GameAction::SwingWeapon), "a cancelled draw cannot release an arrow");
    input.on_key(Key::MouseLeft, true);
    route();
    check(r.pressed(GameAction::SelectSoldiers), "quick selection owns the left button");
    input.on_key(Key::G, false);
    route();
    check(!ui.commanding() && ui.command_group() == 2 && !r.held(GameAction::SwingWeapon) &&
              !r.held(GameAction::SecondaryAction) && r.cancelled(GameAction::DeploySoldiers),
          "release cancels drags without changing group or attacking");
    input.on_key(Key::MouseLeft, false);
    input.on_key(Key::MouseRight, false);
    route();
    input.on_key(Key::MouseLeft, true);
    route();
    check(r.pressed(GameAction::SwingWeapon), "a new click after G attacks normally");
    tap(Key::Tab);
    tap(Key::Tab);
    check(!ui.commanding() && ui.command_group() == 2,
          "Tab closes the panel and preserves selection");
    tap(Key::Digit3);
    tap(Key::F4);
    check(!ui.commanding() && !ui.command_details() && ui.input_modes().orders &&
              controls.formation_orders.empty(),
          "3 F4 opens fire orders without sending a command");
    tap(Key::F2);
    auto const &orders = controls.formation_orders;
    check(orders.size() == 1 && orders.back().action == FormationAction::Fire &&
              !orders.back().enabled && orders.back().number == 3 && !ui.input_modes().orders &&
              ui.command_group() == 3 && !r.pressed(GameAction::Nod),
          "F2 orders hold fire and retains group");
    tap(Key::Digit1);
    tap(Key::F2);
    tap(Key::F4);
    check(orders.size() == 2 && orders.back().number == 1 &&
              orders.back().shape == FormationShape::ShieldWall &&
              !r.pressed(GameAction::CycleLighting),
          "1 F2 F4 forms shield wall");
    tap(Key::Digit2);
    tap(Key::F3);
    tap(Key::F1);
    check(orders.size() == 3 && orders.back().number == 2 &&
              orders.back().order == FormationOrder::Advance,
          "2 F3 F1 orders advance");
    tap(Key::Digit0);
    auto check_order = [&](Key page, Key key, FormationOrder order) {
        auto count = orders.size();
        tap(page);
        tap(key);
        check(orders.size() == count + 1 && !orders.back().number &&
                  orders.back().action == FormationAction::Order && orders.back().order == order &&
                  !ui.input_modes().orders,
              "each command issues the selected order once for all formations");
    };
    check_order(Key::F1, Key::F1, FormationOrder::Move);
    check(orders.back().point == glm::vec2{1, 3}, "tap holds at the leader's position");
    auto const before_hold = orders.size();
    InputState hold;
    auto const start = std::chrono::steady_clock::now();
    auto step_hold = [&](int ms) {
        r.update_game(hold, ui.input_modes(), true, false);
        ui.command_keys(r, groups, {1, 0, 3}, {0, 0, -1}, controls,
                        start + std::chrono::milliseconds(ms));
        hold.begin_frame();
    };
    hold.on_key(Key::F1, true);
    step_hold(0);
    hold.on_key(Key::F1, false);
    step_hold(50);
    check(ui.input_modes().orders && orders.size() == before_hold,
          "first release only opens orders");
    hold.on_key(Key::F1, true);
    step_hold(100);
    step_hold(600);
    check(ui.input_modes().orders && orders.size() == before_hold,
          "holding waits for a ground point");
    hold.on_key(Key::Escape, true);
    step_hold(650);
    hold.on_key(Key::F1, false);
    step_hold(700);
    check(!ui.input_modes().orders && orders.size() == before_hold,
          "escape cancels point selection");
    check_order(Key::F1, Key::F2, FormationOrder::Follow);
    check_order(Key::F1, Key::F3, FormationOrder::Charge);
    check_order(Key::F1, Key::F4, FormationOrder::Hold);
    check_order(Key::F1, Key::F5, FormationOrder::Retreat);
    check_order(Key::F3, Key::F2, FormationOrder::Regroup);
    check_order(Key::F3, Key::F3, FormationOrder::Engage);
    check_order(Key::F3, Key::F4, FormationOrder::Drill);
    tap(Key::F3);
    tap(Key::F5);
    check(orders.back().action == FormationAction::Face, "F3 F5 changes facing");
    tap(Key::F3);
    tap(Key::F6);
    check(orders.back().action == FormationAction::Adherence &&
              orders.back().adherence == FormationAdherence::Strict && !orders.back().number,
          "F3 F6 sets strict adherence for all groups");
    tap(Key::Digit1);
    tap(Key::F3);
    tap(Key::F7);
    check(orders.back().action == FormationAction::Adherence &&
              orders.back().adherence == FormationAdherence::Flexible && orders.back().number == 1,
          "F3 F7 sets flexible adherence for the selected group");
    tap(Key::Digit0);
    tap(Key::F2);
    tap(Key::F8);
    check(orders.back().action == FormationAction::Shape && !orders.back().number &&
              orders.back().shape == FormationShape::Unformed,
          "F2 F8 clears ranks for all groups");
    auto const previous_count = orders.size();
    groups[0].shape = groups[2].shape = FormationShape::Column;
    groups[0].members = {1, 2, 3, 4, 5, 6};
    groups[1].shape = FormationShape::Circle;
    groups[1].members = {7, 8, 9, 10};
    tap(Key::F6);
    tap(Key::F3);
    check(orders.size() == previous_count && ui.input_modes().orders,
          "mixed shapes keep unsupported commands disabled without shifting the keys");
    tap(Key::F1);
    check(orders.size() == previous_count + 1 && !orders.back().number &&
              orders.back().action == FormationAction::AdjustLayout &&
              orders.back().adjustment == LayoutCommand::Tighten,
          "F6 F1 tightens each selected unit relative to its own spacing");
    tap(Key::Digit1);
    tap(Key::F6);
    tap(Key::F5);
    check(ui.input_modes().orders && orders.size() == previous_count + 1,
          "column does not accept more ranks");
    tap(Key::F3);
    check(orders.back().number == 1 && orders.back().adjustment == LayoutCommand::MoreFiles,
          "column F3 adds a file");
    groups[0].shape = FormationShape::Wedge;
    tap(Key::F6);
    tap(Key::F3);
    check(orders.back().adjustment == LayoutCommand::OpenWedge, "wedge F3 increases angle");
    tap(Key::F6);
    tap(Key::F5);
    check(orders.back().adjustment == LayoutCommand::Thicken, "wedge F5 thickens both wings");
    tap(Key::Digit2);
    tap(Key::F6);
    tap(Key::F5);
    check(ui.input_modes().orders, "a four-person circle cannot create a second ring");
    tap(Key::F7);
    check(orders.back().number == 2 && orders.back().adjustment == LayoutCommand::Automatic,
          "F7 keeps its position after disabled controls");
    tap(Key::Tab);
    check(ui.command_details() && ui.command_group() == 2,
          "Tab expands the command panel without losing the group");
    tap(Key::Escape);
    check(!ui.commanding() && !r.pressed(GameAction::ToggleMenu),
          "escape consumes one command exit");
}

void panel_binding()
{
    lc1::GameInputRouter router{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    lc1::InputState input;
    for (auto [key, action] : {std::pair{lc1::Key::H, lc1::GameAction::ToggleGuide},
                               std::pair{lc1::Key::R, lc1::GameAction::ToggleRelations}}) {
        input.on_key(key, true);
        router.update(input, lc1::active_input_contexts({}).view());
        check(router.pressed(action), "guide and relations have gameplay shortcuts");
        input.begin_frame();
        input.on_key(key, false);
        router.update(input, lc1::active_input_contexts({}).view());
        input.begin_frame();
    }
    input.on_key(lc1::Key::B, true);
    router.update(input, lc1::active_input_contexts({}).view());
    check(router.pressed(lc1::GameAction::TogglePlayerInfo), "B opens the character panel");
    input.begin_frame();
    router.update(input, lc1::active_input_contexts({}).view());
    check(!router.pressed(lc1::GameAction::TogglePlayerInfo), "holding B does not repeat toggles");

    input.on_key(lc1::Key::B, false);
    input.on_key(lc1::Key::B, true);
    router.update(input, lc1::active_input_contexts({.menu = true}).view());
    check(!router.pressed(lc1::GameAction::TogglePlayerInfo),
          "UI context suppresses gameplay bindings");
}
} // namespace tests
