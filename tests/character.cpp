#include "lc1/game/character/character.hpp"
#include "character-input.hpp"
#include "character-lookup.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/character/scripted-ai-character-controller.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/crafting.hpp"
#include "lc1/game/world/world-save.hpp"
#include "lc1/scene/model-data.hpp"
#include "lc1/scene/model-instance.hpp"
#include "lc1/tangent-space.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace {

void check(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string{message});
}

bool near(float a, float b)
{
    return std::abs(a - b) < 0.001F;
}

bool near(glm::vec3 a, glm::vec3 b)
{
    return glm::length(a - b) < 0.001F;
}

template <typename Function> void rejects(Function function, std::string_view message)
{
    bool rejected = false;
    try {
        function();
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected, message);
}

lc1::ContinentData make_world_data()
{
    return {
        .origin = {-16.0F, -16.0F},
        .tile_size = 16.0F,
        .tiles = std::vector(2, std::vector<lc1::TileData>(2)),
        .spawn = {1.0F, 0.0F, 2.0F},
        .patches = {},
        .blocks = {{{5, 0, -10}, {5.1F, 4, 10}}},
        .regions = {{lc1::RegionId{1}, "Plain", lc1::RegionType::Plain}},
        .locations = {},
        .roads = {},
        .height_samples = {},
    };
}

lc1::Continent make_world()
{
    return lc1::Continent{make_world_data()};
}

void villager_activity()
{
    using lc1::CharacterAnimation;
    auto const world = make_world();
    lc1::MeleeWeapon weapon{1001, {.attack = 10, .range = 1.5F}};
    lc1::AnimationMotion motion{.attack_start = 0.25F, .attack_end = 0.5F};
    auto &clips = motion.clips;
    clips[static_cast<std::size_t>(CharacterAnimation::Idle)] = {.name = {}, .duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::Walk)] = {
        .name = {}, .duration = 1, .speed_from = 2, .speed_to = 2};
    clips[static_cast<std::size_t>(CharacterAnimation::Sprint)] = {
        .name = {}, .duration = 1, .speed_from = 4, .speed_to = 4};
    clips[static_cast<std::size_t>(CharacterAnimation::WalkStart)] = {.name = {},
                                                                      .duration = 0.5F,
                                                                      .speed_to = 2,
                                                                      .next =
                                                                          CharacterAnimation::Walk,
                                                                      .next_phase = 0.5F};
    clips[static_cast<std::size_t>(CharacterAnimation::WalkToSprint)] = {
        .name = {},
        .duration = 0.5F,
        .speed_from = 2,
        .speed_to = 4,
        .next = CharacterAnimation::Sprint};
    clips[static_cast<std::size_t>(CharacterAnimation::TurnLeft90)] = {
        .name = {}, .duration = 0.5F, .turn = 90};
    clips[static_cast<std::size_t>(CharacterAnimation::Attack)] = {.name = {}, .duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::HitReact)] = {.name = {}, .duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::Death)] = {.name = {}, .duration = 2};
    lc1::CharacterInit config{};
    config.main_hand = &weapon;
    config.animation_motion = motion;
    config.attack_animation_duration = motion[CharacterAnimation::Attack].duration;
    lc1::Character villager{world, {.position = world.spawn()}, config};
    auto const expect_clip = [&](CharacterAnimation clip, float seconds, std::string_view message) {
        auto const animation = villager.timed_animation();
        check(animation && animation->clip == clip && near(animation->seconds, seconds), message);
    };

    auto const spawn = villager.position();
    lc1::CharacterIntent turn{};
    turn.body_direction = glm::vec3{-1, 0, 0};
    apply_character_intent(villager, 0.25F, world, turn);
    expect_clip(CharacterAnimation::TurnLeft90, 0.25F, "in-place turn follows the clip clock");
    check(near(villager.body_yaw(), 45) && near(villager.position(), spawn),
          "a half-complete turn rotates without translating");
    apply_character_intent(villager, 0.25F, world, turn);

    lc1::CharacterIntent movement{};
    movement.move = {-1, 0};
    movement.face_movement = true;
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::WalkStart, 0.25F, "idle transitions through walk start");
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::Walk, 0.5F, "walk starts at its configured phase");
    movement.sprint = true;
    apply_character_intent(villager, 0.75F, world, movement);
    expect_clip(CharacterAnimation::WalkToSprint, 0.25F,
                "sprint starts at the next cycle boundary");
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::Sprint, 0, "sprint transition completes");

    lc1::CharacterIntent swing{};
    swing.swing_weapon = true;
    apply_character_intent(villager, 0, world, swing);
    expect_clip(CharacterAnimation::Attack, 0, "a swing overrides locomotion");
    villager.take_damage(1);
    auto const hit_position = villager.position();
    apply_character_intent(villager, 0.5F, world, movement);
    expect_clip(CharacterAnimation::HitReact, 0.5F, "a hit interrupts the swing");
    check(near(villager.position(), hit_position), "hit reaction locks locomotion");
    villager.take_damage(villager.max_health());
    apply_character_intent(villager, 3, world, movement);
    expect_clip(CharacterAnimation::Death, motion[CharacterAnimation::Death].duration,
                "death keeps its final frame");
}

void crouching()
{
    auto data = make_world_data();
    data.blocks.push_back({{1, 1.55F, -1}, {4, 1.7F, 1}});
    lc1::Continent world{std::move(data)};
    lc1::Character character{world, {.position = {0, 0, 0}}, {.keyid = 44}};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::LeftControl, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    character.update(0.2F, world);
    check(near(character.crouch_amount(), 0.5F) && character.height() < 1.8F &&
              character.eye_position().y < 1.65F,
          "held Ctrl starts a gradual crouch and lowers the eyes");
    controls.crouch = false;
    character.update(0.1F, world);
    check(near(character.crouch_amount(), 0.25F),
          "release reverses a partial crouch without jumping to its endpoint");
    controls.crouch = true;
    character.update(0.4F, world);
    check(near(character.height(), 1.44F) && near(character.body().height, 1.8F),
          "crouching changes collision height while retaining the standing definition");
    controls.jump = true;
    controls.sprint = true;
    character.update(0.1F, world);
    check(character.on_ground() && !character.running(),
          "crouching prevents jumping and sprinting");
    controls = {};
    controls.crouch = true;
    character.move(world, {2, 0, 0});
    controls.crouch = false;
    for (int tick = 0; tick < 60; ++tick)
        character.update(1.0F / 60, world);
    check(character.crouch_amount() > 0 && character.height() <= 1.55F,
          "releasing Ctrl cannot stand through a low ceiling");
    character.move(world, {-2, 0, 0});
    character.update(0.4F, world);
    check(near(character.crouch_amount(), 0) && near(character.height(), 1.8F),
          "leaving the ceiling allows the character to finish standing");
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = false});
    check(!controls.crouch, "UI keyboard capture gates held Ctrl");
}

void blacksmith_forging()
{
    using namespace lc1::game;
    auto continent = make_world();
    lc1::Character player{
        continent, {.position = continent.spawn()}, {.keyid = 101, .name = "Customer"}};
    lc1::Character smith{
        continent, {.position = continent.spawn()}, {.keyid = 4, .name = "Blacksmith"}};
    auto const &iron = pig_iron;
    auto const &helmet = iron_helmet;
    auto &bag = player.bag();
    // This recipe needs 3.05 kg of inputs; give the crafting fixture an explicit capacity.
    bag = Bag{3050};
    check(bag.add(moneta, 5) && bag.add(wood, 1) && bag.add(iron, 1),
          "prepare exact crafting inputs through the public bag interface");
    lc1::DialogCatalog catalog{"runtime/dialogs/catalog.yaml"};
    check(catalog.select(player, smith, lc1::DialogTrigger::Interaction) == "blacksmith",
          "authored smith rule takes precedence over generic interactions");
    auto const script = lc1::DialogScript::load("runtime/dialogs/blacksmith.yaml");
    lc1::Dialog dialog{script};
    dialog.start(player, smith);
    dialog.respond(player, 0);
    dialog.update(1.5F, false, 1.5F);
    check(dialog.response_id(0) == "forge", "exact ingredients allow forging");
    check(bag.remove(moneta, 1), "remove one coin before choosing the stale response");
    dialog.respond(player, 0);
    check(!dialog.displaying_response() && bag.quantity_of(pig_iron.keyid) == 1 &&
              bag.quantity_of(wood.keyid) == 1 && bag.quantity_of(iron_helmet.keyid) == 0,
          "stale unaffordable choice consumes nothing");
    check(dialog.candidate_responses().size() == 1 && dialog.response_id(0) == "cancel",
          "unaffordable crafting still allows exiting");
    check(bag.add(moneta, 1), "restore the missing coin");
    Bag limited{3050};
    check(limited.add(moneta, 5) && limited.add(wood, 1) && limited.add(iron, 1),
          "prepare a bag exactly at its weight limit");
    auto const &recipe = iron_helmet_recipe();
    check(recipe.input_weight == 3050 && recipe.output_weight == 2500,
          "helmet recipe reports the weight of its inputs and outputs");
    Recipe too_large{recipe.inputs, {{&wood, 10}, {&iron, 18}}};
    check(!craft(limited, too_large) && limited.quantity_of(moneta.keyid) == 5 &&
              limited.quantity_of(wood.keyid) == 1 && limited.quantity_of(pig_iron.keyid) == 1,
          "failure on a later output preserves all materials and weight");
    check(can_craft(limited, recipe) && limited.quantity_of(moneta.keyid) == 5,
          "a full bag can craft when consuming the ingredients frees enough weight");
    dialog.clear();
    dialog.start(player, smith);
    dialog.respond(player, 0);
    dialog.update(1.5F, false, 1.5F);
    dialog.respond(player, 0);
    dialog.respond(player, 0);
    check(bag.quantity_of(iron_helmet.keyid) == 1 && bag.quantity_of(moneta.keyid) == 0 &&
              bag.quantity_of(wood.keyid) == 0 && bag.quantity_of(pig_iron.keyid) == 0,
          "forging consumes exactly one recipe and repeated input cannot duplicate the result");
    check(!craft(bag, iron_helmet_recipe()), "missing materials cannot forge a second helmet");
    auto target_script = script;
    auto &target_choice = target_script.nodes[1].choices[0];
    target_choice.customer = lc1::DialogRole::Target;
    target_script.validate();
    auto &smith_bag = smith.bag();
    check(smith_bag.add(moneta, 5) && smith_bag.add(wood, 1) && smith_bag.add(iron, 1),
          "prepare ingredients for the target customer");
    lc1::Dialog target_dialog{target_script};
    target_dialog.start(player, smith);
    target_dialog.respond(player, 0);
    target_dialog.update(1.5F, false, 1.5F);
    check(target_dialog.response_id(0) == "forge", "availability uses the selected customer bag");
    target_dialog.respond(player, 0);
    check(smith_bag.quantity_of(iron_helmet.keyid) == 1 &&
              smith_bag.quantity_of(moneta.keyid) == 0 &&
              smith_bag.quantity_of(pig_iron.keyid) == 0 &&
              smith_bag.quantity_of(wood.keyid) == 0 && bag.quantity_of(iron_helmet.keyid) == 1,
          "Craft uses customer independently of the respondent and recruiter");

    check(bag.remove(helmet, 1) && bag.add(wood, 3) && !bag.add(wood, 1),
          "crafting commits the weight counter together with the stacks");
    Bag overflow{std::numeric_limits<std::uint32_t>::max()};
    auto const max_helmets = std::numeric_limits<std::uint32_t>::max() / helmet.weight;
    check(overflow.add(helmet, max_helmets) && !overflow.add(helmet, 1),
          "capacity checks cannot wrap around the weight counter");
    Recipe overflowing_output{{}, {{&helmet, 1}}};
    check(!craft(overflow, overflowing_output) &&
              overflow.quantity_of(iron_helmet.keyid) == max_helmets,
          "output overflow preserves the existing inventory");
    Resource const crystal{9001, "Crystal", ResourceCategory::Material, 125};
    Bag custom{500};
    check(custom.add(crystal, 4) && custom.quantity_of(crystal.keyid) == 4 &&
              custom.total_weight() == 500 && !custom.add(crystal, 1),
          "new resource records work without an enum or subclass");
    Bag exchange{1500};
    check(!exchange.can_exchange(&flashlight, &sword) && !exchange.exchange(&flashlight, &sword),
          "a missing item cannot be traded out of the bag");
    check(exchange.add(flashlight, 1) && exchange.can_exchange(&flashlight, &sword) &&
              exchange.quantity_of(flashlight.keyid) == 1 && exchange.total_weight() == 500 &&
              exchange.exchange(&flashlight, &sword) && exchange.total_weight() == 1500 &&
              exchange.quantity_of(sword.keyid) == 1 && exchange.quantity_of(flashlight.keyid) == 0,
          "preview preserves the bag and its freed space counts toward an exact-fit exchange");
    Resource const token{9002, "Token", ResourceCategory::Material, 0};
    auto const max_count = std::numeric_limits<std::uint32_t>::max();
    check(exchange.add(token, max_count) && !exchange.can_exchange(&sword, &token) &&
              !exchange.exchange(&sword, &token) && exchange.quantity_of(sword.keyid) == 1 &&
              exchange.exchange(&token, &token) && exchange.quantity_of(token.keyid) == max_count,
          "a full stack rejects another item but can exchange one of its own");
    std::vector<std::uint32_t> catalog_keyids;
    for (auto const *resource : resources)
        catalog_keyids.push_back(resource->keyid);
    std::ranges::sort(catalog_keyids);
    check(std::ranges::adjacent_find(catalog_keyids) == catalog_keyids.end() &&
              find_resource(wood.keyid) == &wood && !find_resource(crystal.keyid),
          "catalog keyids stay unique so a lookup cannot hide a definition");
    Recipe crystal_recipe{{{&crystal, 4}}, {{&moneta, 10}}};
    check(craft(custom, crystal_recipe) && custom.quantity_of(crystal.keyid) == 0 &&
              custom.quantity_of(moneta.keyid) == 10 && custom.total_weight() == 100 &&
              custom.max_weight() == 500,
          "recipes consume and produce resources by their record identities");
    Bag weighted{3000};
    check(weighted.add(wood, 1) && weighted.add(iron, 1) && weighted.total_weight() == 3000 &&
              weighted.max_weight() == 3000 && !weighted.add(moneta, 1),
          "mixed resources use unit weights and reject excess weight without mutation");
    check(weighted.remove(iron, 1) && weighted.total_weight() == 1000 &&
              weighted.add(moneta, 200) && weighted.total_weight() == 3000,
          "removing weighted resources releases exactly their weight");
    check(!weighted.add(helmet, std::numeric_limits<std::uint32_t>::max()) &&
              weighted.total_weight() == 3000,
          "weight multiplication cannot wrap before the capacity check");
    Bag duplicate_inputs{10000};
    check(duplicate_inputs.add(wood, 1), "prepare repeated recipe inputs");
    Recipe repeated{{{&wood, 2}, {&wood, 1}}, {{&helmet, 1}}};
    check(!craft(duplicate_inputs, repeated) && duplicate_inputs.quantity_of(wood.keyid) == 1,
          "repeated inputs cannot consume the same resources twice");
}

void dialog_script_validation()
{
    auto const path = std::filesystem::path{"runtime/dialogs/recruit.yaml"};
    auto const script = lc1::DialogScript::load(path);
    auto invalid = [&](auto change, std::string_view message) {
        auto copy = script;
        change(copy);
        rejects([&] { copy.validate(); }, message);
    };
    invalid([](auto &s) { s.version = 3; }, "unsupported script version is rejected");
    invalid([](auto &s) { s.nodes[0].choices[0].action = lc1::DialogAction::Craft; },
            "Craft requires a recipe ID");
    invalid(
        [](auto &s) {
            s.nodes[0].choices[0].action = lc1::DialogAction::Craft;
            s.nodes[0].choices[0].recipe = "missing_recipe";
        },
        "unknown recipe IDs fail at script validation");

    invalid([](auto &s) { s.entry = "missing"; }, "missing entry is rejected");
    invalid([](auto &s) { s.nodes.push_back(s.nodes.front()); }, "duplicate nodes are rejected");
    invalid([](auto &s) { s.nodes[0].id = "end"; }, "end is a reserved node id");
    invalid([](auto &s) { s.nodes[0].choices[0].next = "missing"; },
            "dangling transitions are rejected");
    invalid([](auto &s) { s.nodes[0].choices[1].id = s.nodes[0].choices[0].id; },
            "duplicate choice ids are rejected");
    invalid([](auto &s) { s.nodes[0].choices.resize(1); },
            "a node needs an always available fallback");
    invalid([](auto &s) { s.nodes[0].choices.clear(); }, "empty choices are rejected");
    invalid([](auto &s) { s.nodes[0].choices.resize(5); }, "five choices are rejected");
    invalid([](auto &s) { s.nodes[0].text = "Hello {unknown}"; },
            "unknown placeholders are rejected");
    invalid([](auto &s) { s.nodes[0].text = "Hello }"; }, "unmatched braces are rejected");

    struct TemporaryFile {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("lc1-dialog-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".yaml");

        ~TemporaryFile()
        {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } temporary;

    auto input = std::ifstream{path};
    std::string const original{std::istreambuf_iterator<char>{input},
                               std::istreambuf_iterator<char>{}};
    auto malformed = [&](std::string text, std::string_view message) {
        {
            auto output = std::ofstream{temporary.path};
            output << text;
        }
        rejects([&] { lc1::DialogScript::load(temporary.path); }, message);
    };
    malformed(original + "unexpected: true\n", "unknown YAML fields are rejected");
    auto replaced = [&](std::string_view from, std::string_view to) {
        auto text = original;
        auto const at = text.find(from);
        check(at != std::string::npos, "test replacement exists in script");
        text.replace(at, from.size(), to);
        return text;
    };
    malformed(replaced("condition: CanRecruit", "condition: Unknown"),
              "unknown condition names are rejected");
    malformed(replaced("action: Recruit", "action: Unknown"), "unknown action names are rejected");
    malformed(replaced("        action: Recruit\n", ""), "missing fields are rejected");
    malformed(replaced("        action: Recruit", "        typo: Recruit"),
              "nested unknown fields are rejected");
    malformed("nodes: [", "malformed YAML is rejected");
    rejects([&] { lc1::DialogScript::load(temporary.path / "missing"); },
            "missing files are rejected");
}

// Finish the spoken response so assertions can inspect the following node.
void choose(lc1::Dialog &dialog, lc1::Character &character, int index)
{
    dialog.respond(character, index);
    if (dialog.displaying_response())
        dialog.update(1.5F, false, 1.5F);
}

void companion_orders()
{
    auto const world = make_world();
    lc1::Faction faction{1, "Faction"};
    lc1::DialogSystem dialogs{"runtime/dialogs/catalog.yaml"};
    lc1::Party party{1, faction.keyid()};
    lc1::Party other{2, faction.keyid()};
    auto config = [](std::uint32_t id, lc1::Party &owner) {
        return lc1::CharacterInit{.keyid = id,
                                  .name = "Character",
                                  .sex = false,
                                  .age = 18,
                                  .party = &owner,
                                  .level = 1,
                                  .equipment = {},
                                  .main_hand = nullptr};
    };
    lc1::Character leader{world, {.position = {0, 0, 0}}, config(1, party)};
    lc1::Character member{world, {.position = {-8, 0, 0}}, config(2, party)};
    lc1::Character captive{world, {.position = {-6, 0, 0}}, config(3, party)};
    lc1::Character stranger{world, {.position = {-4, 0, 0}}, config(4, other)};
    lc1::Character far_leader{world, {.position = {10, 0, 0}}, config(5, party)};
    auto const characters = character_lookup({&leader, &member, &captive, &stranger, &far_leader});
    lc1::IdleAiCharacterController far_ai{dialogs, characters};
    far_leader.set_controller(&far_ai);
    party.restore_roster(&leader, {&member, &far_leader}, {&captive});
    check(!party.can_manage_equipment(leader.id(), captive.id(), false),
          "captives are outside the leader's equipment authority");
    other.restore_roster(&stranger, {}, {});
    check(!party.can_command(member, leader) && !party.can_command(leader, captive) &&
              !party.can_command(leader, stranger) && !party.can_command(leader, leader),
          "commands require a leader and an ordinary member of the same party");
    rejects([&] { party.command(member, leader, lc1::CompanionOrder::Follow); },
            "members cannot command their leader");
    rejects([&] { party.command(leader, captive, lc1::CompanionOrder::Follow); },
            "captives cannot receive orders");
    rejects([&] { party.command(leader, member, lc1::CompanionOrder::None); },
            "orders cannot re-enable a discarded patrol");
    lc1::DemoAiCharacterController member_ai{
        dialogs, characters, std::array{&leader},
        std::vector<lc1::Waypoint>{{.position = {-8, 0, 0}}, {.position = {-12, 0, 0}}}};
    member.set_controller(&member_ai);
    auto *const member_controller = member.controller();
    party.command(leader, member, lc1::CompanionOrder::Follow);
    check(member.controller() == member_controller &&
              member.ai_controller()->companion_order() == lc1::CompanionOrder::Follow,
          "following changes the existing patrol controller without replacing it");
    auto step = [&](lc1::Character &character, float delta_seconds) {
        character.update(delta_seconds, world);
    };
    step(member, 0.1F);
    check(member.position().x > -8.0F, "followers move toward their leader");
    for (int i = 0; i < 100; ++i)
        step(member, 0.1F);
    check(near(member.position(), {-2, 0, 0}), "followers stop at two metres without overshooting");
    auto const stopped = member.position();
    step(member, 10.0F);
    check(near(member.position(), stopped), "a long frame does not move a settled follower");
    party.command(leader, member, lc1::CompanionOrder::Wait);
    leader.move(world, {-4, 0, 0});
    step(member, 0.1F);
    check(near(member.position(), stopped), "waiting members stay when their leader moves");
    member.request_jump();
    step(member, 0.1F);
    check(!member.on_ground(), "waiting preserves gravity and jumping");
    for (int i = 0; i < 30; ++i)
        step(member, 0.1F);
    check(member.on_ground(), "waiting members still land");
    party.command(leader, member, lc1::CompanionOrder::Follow);
    party.change_leader(characters, far_leader.id());
    for (int i = 0; i < 100; ++i)
        step(member, 0.1F);
    check(member.position().x <= 4.701F && member.position().x > 4.6F,
          "following obeys collision and cannot cross a wall without a path");
    auto const saved = lc1::serialize_character(member);
    check(saved.companion_order == lc1::CompanionOrder::Follow && !saved.patrol,
          "a follow order is serialized independently of the patrol controller");
    party.change_leader(characters, leader.id());
    party.command(leader, member, lc1::CompanionOrder::Wait);
    check(lc1::serialize_character(member).companion_order == lc1::CompanionOrder::Wait,
          "wait is distinguishable from a stopped patrol");

    auto const script = lc1::DialogScript::load("runtime/dialogs/companion.yaml");
    lc1::Dialog dialog{script};
    check(dialog.start(leader, member), "leaders can talk to their members");
    auto choose_id = [&](std::string_view id) {
        for (std::size_t i = 0; i < dialog.candidate_responses().size(); ++i)
            if (dialog.response_id(i) == id) {
                dialog.respond(leader, static_cast<int>(i));
                return;
            }
        throw std::runtime_error("missing companion command");
    };
    choose_id("follow");
    check(member.companion_order() == lc1::CompanionOrder::Follow && dialog.displaying_response(),
          "the authored follow response issues an order");
    dialog.update(1.5F, false, 1.5F);
    check(!dialog.target(), "a companion command closes after displaying the response");
    dialog.start(leader, member);
    choose_id("wait");
    check(member.companion_order() == lc1::CompanionOrder::Wait,
          "the authored wait response issues an order");
    dialog.update(1.5F, false, 1.5F);
    dialog.start(leader, member);
    party.change_leader(characters, far_leader.id());
    choose_id("follow");
    check(member.companion_order() == lc1::CompanionOrder::Wait && !dialog.displaying_response(),
          "stale command choices recheck authority before changing orders");
    check(dialog.candidate_responses().size() == 2,
          "unauthorized speakers see chat and goodbye without command choices");
    party.command(far_leader, member, lc1::CompanionOrder::Follow);
    party.change_leader(characters, member.id());
    check(party.leader() == member.id() && member.controller() == member_controller &&
              member.companion_order() == lc1::CompanionOrder::None &&
              party.has_member(far_leader.id()) && !party.has_member(member.id()),
          "promotion demotes the previous leader and clears the new leader's follow order");
    auto *const far_controller = far_leader.controller();
    party.command(member, far_leader, lc1::CompanionOrder::Follow);
    party.change_leader(characters, std::nullopt);
    check(!party.leader() && far_leader.controller() == far_controller &&
              party.has_member(member.id()) &&
              far_leader.companion_order() == lc1::CompanionOrder::None,
          "clearing leadership retains members without unrestorable companion orders");
}

void recruitment_dialog()
{
    auto const world = make_world();
    lc1::Faction faction{1, "Faction"};
    lc1::DialogSystem dialogs{"runtime/dialogs/catalog.yaml"};
    lc1::Party party{1, faction.keyid()};
    lc1::Party other{2, faction.keyid()};
    auto const config = [](std::uint32_t keyid, std::string_view name, lc1::Party &owner) {
        return lc1::CharacterInit{.keyid = keyid,
                                  .name = std::string{name},
                                  .sex = false,
                                  .age = 18,
                                  .party = &owner,
                                  .level = 1,
                                  .equipment = {},
                                  .main_hand = nullptr};
    };
    lc1::Character player{world, {.position = world.spawn()}, config(1, "Player", party)};
    lc1::Character npc{world, {.position = world.spawn()}, config(2, "Recruit", party)};
    lc1::Character stranger{world, {.position = world.spawn()}, config(3, "Stranger", other)};
    lc1::Character outsider{world, {.position = world.spawn()}, config(4, "Outsider", other)};
    lc1::Character captive{world, {.position = world.spawn()}, config(5, "Captive", other)};
    lc1::Character reordered_recruit{
        world, {.position = world.spawn()}, config(6, "New recruit", other)};
    auto const characters =
        character_lookup({&player, &npc, &stranger, &outsider, &captive, &reordered_recruit});
    party.restore_roster(&player, {}, {&npc});
    rejects([&] { party.restore_roster(nullptr, {}, {}); },
            "assembly cannot overwrite a live roster");
    rejects([&] { party.change_leader(characters, npc.id()); }, "a captive cannot become leader");
    std::vector<std::unique_ptr<lc1::CharacterController>> controllers;
    for (auto *character : {&outsider, &reordered_recruit}) {
        auto &controller = controllers.emplace_back(
            std::make_unique<lc1::IdleAiCharacterController>(dialogs, characters));
        character->set_controller(controller.get());
    }
    other.restore_roster(&stranger, {&outsider, &reordered_recruit}, {&captive});
    lc1::DemoAiCharacterController npc_ai{dialogs, character_lookup({&player}), std::array{&player},
                                          std::vector<lc1::Waypoint>{{.position = world.spawn()}}};
    npc.set_controller(&npc_ai);

    // Exercise authored transitions and reordered choices before changing party state.
    auto script = lc1::DialogScript::load("runtime/dialogs/recruit.yaml");
    script.nodes.resize(1);
    script.nodes[0].choices[0].id = "recruit";
    script.nodes[0].choices[0].action = lc1::DialogAction::Recruit;
    script.nodes[0].choices[0].next = "end";
    auto follow_up = script.nodes.front();
    follow_up.id = "details";
    follow_up.text = "Welcome, {talker_name}.";
    std::ranges::reverse(follow_up.choices);
    script.nodes.push_back(std::move(follow_up));
    script.nodes[0].choices.insert(script.nodes[0].choices.begin(),
                                   {.id = "details",
                                    .text = "Tell me more, {target_name}.",
                                    .condition = lc1::DialogCondition::Always,
                                    .action = lc1::DialogAction::None,
                                    .recruiter = lc1::DialogRole::Talker,
                                    .npc_priority = 0,
                                    .next = "details"});
    lc1::Dialog branching{script};
    branching.start(player, npc);
    check(branching.current_speech_text() == "Hello, I am Recruit!" &&
              branching.candidate_responses()[0] == "Tell me more, Recruit.",
          "target placeholders expand in speech and choices");
    check(branching.response_id(0) == "details" && branching.response_id(99).empty(),
          "visible choices retain stable ids and invalid indices are empty");
    choose(branching, player, 0);
    check(branching.current_node_id() == "details" &&
              branching.current_speech_text() == "Welcome, Player." &&
              branching.response_id(0) == "goodbye" && branching.response_id(1) == "recruit",
          "a choice jumps to its authored node and preserves authored choice order");
    choose(branching, player, 0);
    check(!branching.target() && branching.current_node_id().empty(),
          "goodbye in the first position does not recruit");

    auto const recruitment_script = lc1::DialogScript::load("runtime/dialogs/recruit.yaml");
    lc1::Dialog dialog{recruitment_script};
    dialog.start(player, npc);
    check(dialog.target() == &npc && dialog.candidate_responses().size() == 2,
          "an own captive offers recruitment and goodbye");
    choose(dialog, player, -1);
    choose(dialog, player, 2);
    choose(dialog, stranger, 0);
    check(party.members().empty() && dialog.target() == &npc,
          "invalid choices and other talkers cannot recruit or close the conversation");
    choose(dialog, player, 1);
    check(!dialog.target() && dialog.candidate_responses().empty() &&
              dialog.current_speech_text().empty() && party.captives().size() == 1 &&
              npc.controller(),
          "goodbye clears all dialogue state without changing the NPC");

    dialog.start(player, npc);
    auto const bindings = lc1::default_game_bindings();
    lc1::GameInputRouter router{bindings, lc1::GameInputContext::Gameplay};
    lc1::InputState input;
    input.on_key(lc1::Key::Digit1, true);
    router.update(input);
    check(router.pressed(lc1::GameAction::DialogResponse0), "key 1 selects the first response");
    if (router.pressed(lc1::GameAction::DialogResponse0))
        choose(dialog, player, 0);
    check(dialog.current_node_id() == "offer" && party.members().empty() &&
              party.captives().size() == 1,
          "an invitation advances to confirmation without recruiting");
    choose(dialog, player, 1);
    check(dialog.current_node_id() == "greeting" && party.members().empty(),
          "the player can return to the previous round without recruiting");
    choose(dialog, player, 0);
    choose(dialog, player, 0);
    check(dialog.current_node_id() == "joined" && party.members().size() == 1 &&
              party.members().front() == npc.id() && party.captives().empty() &&
              npc.party() == &party && npc.controller() &&
              npc.companion_order() == lc1::CompanionOrder::Follow,
          "recruiting releases an own captive, adds membership and stops the old patrol");
    check(dialog.candidate_responses().size() == 1 && dialog.response_id(0) == "goodbye",
          "successful recruitment advances to an acknowledgement round");
    choose(dialog, player, 0);
    check(!dialog.target(), "the final response closes the multi-round dialogue");
    choose(dialog, player, 0);
    dialog.start(player, npc);
    check(dialog.candidate_responses().size() == 1, "an existing companion only offers goodbye");
    choose(dialog, player, 0);
    check(party.members().size() == 1, "repeated responses cannot duplicate membership");
    rejects([&] { party.recruit(player, npc); }, "duplicate recruitment is rejected");
    check(!party.can_recruit(player, player) && !party.can_recruit(player, stranger) &&
              !party.can_recruit(npc, stranger),
          "self, foreign leaders and nonleader recruiters cannot recruit");

    check(party.can_recruit(player, outsider), "another party's ordinary member is eligible");
    dialog.start(player, outsider);
    choose(dialog, player, 0);
    party.recruit(player, outsider);
    choose(dialog, player, 0);
    check(dialog.target() == &outsider && dialog.candidate_responses().size() == 2 &&
              dialog.current_node_id() == "offer" && party.members().size() == 2 &&
              other.members().size() == 1 && other.members().front() == reordered_recruit.id() &&
              outsider.party() == &party && other.leader() == stranger.id(),
          "stale choices refresh without a second transfer and preserve the source leader");
    choose(dialog, player, 1);
    check(!dialog.target(), "a stale confirmation can still exit the dialogue");

    auto const roster = lc1::serialize_party(party);
    auto const saved_npc = lc1::serialize_character(npc);
    auto const saved_state = lc1::serialize_character(npc);
    check(roster.leader == 1 && roster.members.size() == 2 &&
              !std::ranges::contains(roster.members, 1U) && roster.captives.empty() &&
              saved_npc.party == 1 && !saved_state.patrol && near(saved_state.x, npc.position().x),
          "serialization retains recruitment, a separate leader and the stopped patrol");

    rejects([&] { party.recruit(player, captive); }, "foreign captives cannot be recruited");
    check(captive.party() == &other && other.captives().size() == 1 && party.members().size() == 2,
          "a rejected transfer leaves both parties unchanged");

    // Always does not bypass the action's own eligibility check.
    auto reordered_script = script;
    reordered_script.nodes[1].choices[1].condition = lc1::DialogCondition::Always;
    lc1::Dialog reordered{reordered_script};
    reordered.start(player, reordered_recruit);
    choose(reordered, player, 0);
    choose(reordered, player, 1);
    check(!reordered.target() && reordered_recruit.party() == &party,
          "recruitment executes by authored action rather than visible index");
    reordered.start(player, reordered_recruit);
    choose(reordered, player, 0);
    check(reordered.candidate_responses().size() == 1 && reordered.response_id(0) == "goodbye",
          "an Always recruit choice still checks gameplay eligibility");
    reordered.clear();

    dialog.start(player, player);
    check(!dialog.target(), "self conversation is ignored");

    input.begin_frame();
    input.on_key(lc1::Key::Digit2, true);
    router.push(lc1::GameInputContext::Ui);
    router.update(input);
    check(!router.pressed(lc1::GameAction::DialogResponse1), "UI context gates response input");
    router.pop();
    router.update(input);
    check(router.pressed(lc1::GameAction::DialogResponse1), "key 2 selects the second response");
}

void jumping()
{
    auto const world = make_world();
    auto make_character = [&] { return lc1::Character{world, {.position = world.spawn()}, {}}; };
    auto character = make_character();
    check(character.on_ground(), "spawn starts grounded");
    character.request_jump();
    apply_character_intent(character, 0.0F, world, {});
    check(character.on_ground(), "zero-time update does not start a jump");
    apply_character_intent(character, 0.01F, world, {});
    check(!character.on_ground() && character.position().y > 0.0F, "jump leaves the ground");
    float const airborne_height = character.position().y;
    character.walk(0.01F, world, {1, 0, 0}, false);
    check(near(character.position().y, airborne_height), "walking preserves jump height");
    check(character.position().x > world.spawn().x, "walking works while airborne");
    character.move(world, {10, 0, 0});
    check(character.position().x < 4.701F, "jump retains ground-plane obstacle blocking");
    character.request_jump();
    apply_character_intent(character, 0.01F, world, {});
    float const expected_height =
        std::sqrt(2.0F * lc1::gravityf * 0.5F) * 0.02F - 0.5F * lc1::gravityf * 0.02F * 0.02F;
    check(near(character.position().y, expected_height), "airborne request cannot double jump");
    for (int i = 0; i < 200; ++i)
        apply_character_intent(character, 0.01F, world, {});
    check(character.on_ground() && character.position().y == 0.0F, "landing clamps to ground");
    apply_character_intent(character, 0.1F, world, {});
    check(character.position().y == 0.0F, "landing clears falling velocity");
    character.request_jump();
    apply_character_intent(character, 0.01F, world, {});
    check(near(character.position().y, airborne_height), "subsequent jump has the same impulse");

    for (float const step : {1.0F / 30.0F, 1.0F / 60.0F, 1.0F / 144.0F}) {
        auto jumper = make_character();
        jumper.request_jump();
        float peak = 0.0F;
        for (int i = 0; i < 300; ++i) {
            apply_character_intent(jumper, step, world, {});
            peak = std::max(peak, jumper.position().y);
        }
        check(std::abs(peak - 0.5F) < 0.002F, "jump height is stable across frame rates");
        check(jumper.on_ground(), "jump lands at each frame rate");
    }
    auto long_frame = make_character();
    apply_character_intent(long_frame, 1.0F, world, {.jump = true});
    check(long_frame.on_ground() && near(long_frame.position().y, 0.0F),
          "a long frame completes the jump without discarding time or repeating the request");
    lc1::Character falling{world, {.position = {0, 12, 0}}, {}};
    apply_character_intent(falling, 0.5F, world, {});
    check(!falling.on_ground() && near(falling.position().y, 12.0F - 0.5F * lc1::gravityf * 0.25F),
          "gravity advances through the full long frame");
    apply_character_intent(falling, 2.0F, world, {});
    check(falling.on_ground() && near(falling.position().y, 0.0F),
          "a long fall lands without passing through the ground");
    rejects([&] { apply_character_intent(character, -1.0F, world, {}); },
            "negative update time is rejected");
    rejects(
        [&] {
            apply_character_intent(character, std::numeric_limits<float>::quiet_NaN(), world, {});
        },
        "nonfinite update time is rejected");

    auto first = make_character();
    auto first_intent = lc1::PlayerCharacterController::first_person(first, {}, {});
    first_intent.jump = true;
    apply_character_intent(first, 0.01F, world, first_intent);
    check(!first.on_ground(), "first-person controller requests jump");
    auto third = make_character();
    auto third_intent = lc1::PlayerCharacterController::third_person({}, {0, 0, -1});
    third_intent.jump = true;
    apply_character_intent(third, 0.01F, world, third_intent);
    check(!third.on_ground(), "third-person controller requests jump");
}

void pose_and_movement()
{
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    check(near(character.position(), world.spawn()),
          "character starts at the supplied world spawn");
    check(near(character.body_heading(), {0, 0, -1}) &&
              near(character.look_direction(), {0, 0, -1}),
          "initial body and look face -Z");
    character.set_body_yaw(450.0F);
    check(near(character.body_heading(), {-1, 0, 0}), "body yaw wraps and uses +Y rotation");
    character.set_look_angles(-90.0F, 100.0F);
    check(near(character.look_yaw(), -85) && near(character.look_pitch(), 89),
          "relative look angles have head limits");
    check(near(glm::length(character.look_direction()), 1) &&
              near(glm::length(character.right()), 1),
          "look basis remains normalized near vertical pitch");

    auto const body = character.body_heading();
    character.move(world, {10, 0, 3});
    check(near(character.position(), {4.7F, 0, 5}), "displacement sweeps and slides at a wall");
    check(near(character.body_heading(), body), "moving does not silently turn the body");
    auto const matrix = character.transform().model_matrix();
    check(near(glm::vec3{matrix * glm::vec4{0, 0, 0, 1}}, character.position()),
          "drawing and collision use the same world position");
    check(near(glm::vec3{matrix * glm::vec4{0, 0, -1, 0}}, body),
          "drawing and body heading use the same rotation");
    check(near(character.eye_position(), character.position() + glm::vec3{0, 1.65F, 0}),
          "eye height stays relative to the resolved feet position");

    lc1::Character walker{world, {.position = world.spawn()}, {}};
    walker.set_look_angles(0, 89);
    walker.walk(0.1F, world, walker.look_direction(), false);
    check(near(walker.position(), world.spawn() + glm::vec3{0, 0, -walker.walk_speed() * 0.1F} *
                                                      std::cos(glm::radians(89.0F))),
          "walk discards vertical direction and preserves analog magnitude");
    walker.walk(0.1F, world, {0, 0, -1}, true);
    check(near(walker.position().y, 0), "running cannot make the ground character fly");

    lc1::Character configured{world,
                              {.position = {0, 0, 0}},
                              {.level = 10, .base_walk_speed = 8, .run_speed_bonus = 6},
                              {.eye_height = 1.2F}};
    configured.walk(0.1F, world, {0, 0, -0.5F}, false);
    float const expected_walk_speed = 8.0F + std::log(2.0F);
    check(near(configured.position(), {0, 0, -expected_walk_speed * 0.05F}) &&
              near(configured.eye_position().y, 1.2F),
          "configured base walking speed retains agility and body eye height");
    auto const walking_position = configured.position();
    configured.walk(0.1F, world, {0, 0, -1}, true);
    check(near(configured.position(),
               walking_position + glm::vec3{0, 0, -(expected_walk_speed + 6.0F) * 0.1F}),
          "running adds the configured bonus to walking speed");

    for (float invalid :
         {-1.0F, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        rejects([&] { lc1::Character bad{world, {}, {.base_walk_speed = invalid}}; },
                "invalid base walking speed is rejected");
        rejects([&] { lc1::Character bad{world, {}, {.run_speed_bonus = invalid}}; },
                "invalid running bonus is rejected");
    }

    auto const before = character.position();
    rejects([&] { character.move(world, {0, 1, 0}); }, "ground move rejects vertical displacement");
    rejects([&] { character.walk(-1, world, {1, 0, 0}, false); }, "negative time is rejected");
    rejects([&] { character.set_look_angles(std::numeric_limits<float>::quiet_NaN(), 0); },
            "non-finite look input is rejected");
    check(near(character.position(), before), "invalid input leaves position unchanged");
    rejects([&] { lc1::Character blocked{world, {.position = {5, 0, 0}}, {}}; },
            "obstructed character spawn is rejected");
    rejects([&] { lc1::Character scaled{world, {.scale = {2, 2, 2}}, {}}; },
            "visual unit correction cannot silently scale a collision body");
    rejects([&] { lc1::Character invalid{world, {}, {}, {.height = 0}}; },
            "invalid body configuration is rejected");
}

void height_and_support()
{
    auto data = make_world_data();
    data.origin = {-32.0F, -32.0F};
    data.tile_size = 16.0F;
    data.tiles = std::vector(4, std::vector<lc1::TileData>(4));
    data.spawn = {0.0F, 0.0F, 0.0F};
    data.blocks.clear();
    data.height_samples.assign(5, std::vector<float>(5, 0.0F));
    for (std::size_t z = 0; z < data.height_samples.size(); ++z) {
        for (std::size_t x = 0; x < data.height_samples[z].size(); ++x) {
            float const world_x = data.origin.x + static_cast<float>(x) * data.tile_size;
            data.height_samples[z][x] = std::clamp((world_x - 0.0F) * 0.25F, 0.0F, 4.0F);
        }
    }
    lc1::Continent const world{std::move(data)};

    auto const slope = world.terrain_sample({8.0F, 0.0F});
    check(slope && near(slope->height, 2.0F), "terrain height is bilinearly interpolated");
    check(slope->normal.y < 0.999F && slope->normal.x < 0.0F,
          "terrain normal points uphill from the rising slope");

    auto const support = lc1::WorldCollision{world}.support_below({8.0F, 2.5F, 0.0F}, 1.0F);
    check(support && near(support->height, 2.0F), "support query finds the slope under the feet");
    check(!lc1::WorldCollision{world}.support_below({8.0F, 5.0F, 0.0F}, 1.0F),
          "support query does not snap to a surface farther below than requested");

    lc1::Character walker{world, {.position = {0.0F, 0.0F, 0.0F}}, {}};
    check(walker.on_ground() && near(walker.position().y, 0.0F),
          "character spawns on the sampled ground height");

    lc1::Character slightly_above{world, {.position = {0.0F, 0.2F, 0.0F}}, {}};
    check(slightly_above.on_ground() && near(slightly_above.position().y, 0.0F),
          "spawn within step range snaps down to the support surface");

    lc1::Character airborne{world, {.position = {0.0F, 5.0F, 0.0F}}, {}};
    check(!airborne.on_ground() && near(airborne.position().y, 5.0F),
          "spawning in the air is allowed and does not fail construction");
    for (int frame = 0; frame < 300; ++frame)
        apply_character_intent(airborne, 1.0F / 60.0F, world, {});
    check(airborne.on_ground() && near(airborne.position().y, 0.0F),
          "an airborne character falls and lands on the sampled ground");
    for (int frame = 0; frame < 30; ++frame) {
        walker.walk(0.1F, world, {1.0F, 0.0F, 0.0F}, false);
        apply_character_intent(walker, 0.1F, world, {});
    }
    check(walker.position().y > 2.0F && walker.on_ground(),
          "grounded character follows a rising terrain surface");
    float const uphill_height = walker.position().y;

    for (int frame = 0; frame < 30; ++frame) {
        walker.walk(0.1F, world, {-1.0F, 0.0F, 0.0F}, false);
        apply_character_intent(walker, 0.1F, world, {});
    }
    check(walker.position().y < uphill_height && walker.on_ground(),
          "grounded character follows a descending terrain surface");

    auto platform_data = make_world_data();
    platform_data.blocks.clear();
    platform_data.blocks.push_back(
        {{0.0F, 0.0F, -5.0F}, {10.0F, 3.0F, 5.0F}, lc1::ContinentSurface::Stone, true, true});
    lc1::Continent const platform_world{std::move(platform_data)};
    lc1::Character on_platform{platform_world, {.position = {5.0F, 3.0F, 0.0F}}, {}};
    check(on_platform.on_ground() && near(on_platform.position().y, 3.0F),
          "character can spawn on a walkable block top");
    auto const beneath =
        lc1::WorldCollision{platform_world}.support_below({5.0F, 3.0F, 0.0F}, 0.1F);
    check(beneath && near(beneath->height, 3.0F),
          "block tops participate in the same support query as terrain");
    on_platform.request_jump();
    apply_character_intent(on_platform, 0.01F, platform_world, {});
    check(!on_platform.on_ground() && on_platform.position().y > 3.0F,
          "jumping from a raised platform leaves the platform surface");
    for (int frame = 0; frame < 300; ++frame)
        apply_character_intent(on_platform, 0.01F, platform_world, {});
    check(on_platform.on_ground() && near(on_platform.position().y, 3.0F),
          "jumping on a raised platform lands back on the platform, not world Y=0");
}

void long_frame_platform_motion()
{
    auto data = make_world_data();
    data.blocks = {{{-2, 0, -8}, {2, 0.3F, 0}, lc1::ContinentSurface::Stone, true, true}};
    lc1::Continent const world{std::move(data)};
    lc1::Character long_frame{world, {.position = {0, 0, 2}}, {}};
    lc1::Character short_frames{world, {.position = {0, 0, 2}}, {}};
    lc1::CharacterIntent const intent{.move = {0, -1}};
    apply_character_intent(long_frame, 1.0F, world, intent);
    for (int i = 0; i < 60; ++i)
        apply_character_intent(short_frames, 1.0F / 60.0F, world, intent);
    check(near(long_frame.position(), {0, 0.3F, 2 - long_frame.walk_speed()}) &&
              long_frame.on_ground(),
          "a long frame walks the full distance and climbs a low platform");
    check(near(long_frame.position(), short_frames.position()),
          "long and short frames agree when crossing a platform edge");
}

void ceiling_collision()
{
    auto data = make_world_data();
    data.blocks = {
        {{-2, 2, -2}, {2, 2.02F, 2}, lc1::ContinentSurface::Stone, true, false},
        {{-2, 1.9F, -2}, {2, 1.95F, 2}, lc1::ContinentSurface::Stone, false, false},
        {{-2, 3, -2}, {2, 3.02F, 2}, lc1::ContinentSurface::Stone, true, false},
    };
    lc1::Continent const world{std::move(data)};
    auto const ceiling = lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, 2.0F, 0.3F);
    check(ceiling && near(*ceiling, 2.0F), "ceiling query finds the nearest solid underside");
    check(!lc1::WorldCollision{world}.ceiling_above({3, 1.8F, 0}, 2.0F, 0.3F),
          "ceiling query excludes a horizontally separated roof");
    check(!lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, 0.1F, 0.3F),
          "ceiling query respects the sweep distance and ignores non-solid decoration");
    check(lc1::WorldCollision{world}.ceiling_above({2.2F, 1.8F, 0}, 0.5F, 0.3F).has_value(),
          "ceiling collision includes partial body footprint overlap");
    rejects([&] { lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, -1.0F, 0.3F); },
            "ceiling query rejects negative sweep distance");

    // Deliberately use one large step: the sweep must not jump through a thin roof.
    lc1::Character character{world, {}, {}, {}, {.max_step_seconds = 1.0}};
    apply_character_intent(character, 0.2F, world, {.jump = true});
    check(character.position().y > 0.0F && character.position().y < 0.2F &&
              lc1::WorldCollision{world}.can_stand(character.position(), character.half_width(),
                                                   character.height()),
          "jump hits a thin ceiling and falls for the remaining time in the same step");
    apply_character_intent(character, 1.0F, world, {});
    check(character.on_ground() && near(character.position().y, 0.0F),
          "ceiling impact does not leave upward velocity or prevent landing");

    lc1::Character edge{world, {.position = {2.2F, 0, 0}}, {}};
    apply_character_intent(edge, 0.2F, world, {.jump = true});
    check(edge.position().y < 0.2F && lc1::WorldCollision{world}.can_stand(
                                          edge.position(), edge.half_width(), edge.height()),
          "the edge of a character's head cannot pass through a roof");
}

void motion_configuration()
{
    auto const world = make_world();
    lc1::Character character{
        world, {}, {}, {}, {.gravity = 4.0F, .jump_height = 2.0F, .max_step_seconds = 1.0}};
    check(near(character.jump_height(), 2.0F), "character exposes its configured jump height");
    apply_character_intent(character, 1.0F, world, {.jump = true});
    check(near(character.position().y, 2.0F) && !character.on_ground(),
          "configured gravity and jump height determine the apex");
    apply_character_intent(character, 1.0F, world, {});
    check(character.on_ground() && near(character.position().y, 0.0F),
          "configured jump returns to the same support");

    lc1::Character crossing_apex{world, {}, {}, {}, {.max_step_seconds = 1.0}};
    apply_character_intent(crossing_apex, 0.6F, world, {.jump = true});
    float const expected =
        std::sqrt(2.0F * lc1::gravityf * 0.5F) * 0.6F - 0.5F * lc1::gravityf * 0.6F * 0.6F;
    check(near(crossing_apex.position().y, expected) && !crossing_apex.on_ground(),
          "a step crossing the apex preserves the ballistic trajectory");
    apply_character_intent(crossing_apex, 0.1F, world, {});
    check(crossing_apex.on_ground(), "descending sweep starts at the apex and reaches the ground");

    for (auto const settings : {
             lc1::CharacterMotionSettings{.gravity = 0.0F},
             lc1::CharacterMotionSettings{.jump_height = -1.0F},
             lc1::CharacterMotionSettings{.max_step_seconds = 0.0},
             lc1::CharacterMotionSettings{.max_step_seconds =
                                              std::numeric_limits<double>::infinity()},
         }) {
        rejects([&] { lc1::Character invalid{world, {}, {}, {}, settings}; },
                "invalid motion configuration is rejected");
    }

    // Identity and address remain stable while parties, dialogs and registries borrow a character.
    static_assert(!std::is_move_constructible_v<lc1::Character>);
    static_assert(!std::is_move_assignable_v<lc1::Character>);
    static_assert(std::is_same_v<decltype(std::declval<lc1::Character &>().equipment()),
                                 std::map<lc1::EquipmentType, lc1::Equipment *> const &>);
    // Motion itself has no persistent pose borrow and remains independently movable.
    lc1::WorldCollision collision{world};
    lc1::CharacterBody body;
    glm::vec3 position{};
    lc1::CharacterMotion original{collision, body, position};
    original.request_jump();
    original.update(0.1F, collision, body, position, {});
    auto moved = std::move(original);
    moved.update(1.0F, collision, body, position, {});
    check(moved.on_ground() && near(position.y, 0.0F),
          "moving motion state preserves its trajectory");
}

void player_controllers()
{
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    float const distance = character.walk_speed() * 0.1F;
    auto apply = [&](lc1::CharacterIntent const &intent) {
        apply_character_intent(character, 0.1F, world, intent);
    };
    apply(lc1::PlayerCharacterController::first_person(character, {0, 1}, {1800, -1200}));
    check(near(character.position(), world.spawn() + glm::vec3{distance, 0, 0}),
          "first-person movement follows mouse yaw but stays horizontal at high pitch");
    check(near(character.body_heading(), {1, 0, 0}) && near(character.look_pitch(), 60),
          "mouse right turns right and mouse up looks up");
    auto const facing = character.body_heading();
    apply(lc1::PlayerCharacterController::first_person(character, {0, -1}, {}));
    check(near(character.position(), world.spawn()) && near(character.body_heading(), facing),
          "walking backward does not turn the character around");
    apply(lc1::PlayerCharacterController::first_person(character, {1, 0}, {}));
    check(near(character.position(), world.spawn() + glm::vec3{0, 0, distance}),
          "first-person strafe uses the horizontal right vector");
    auto const before = character.position();
    apply(lc1::PlayerCharacterController::third_person({0, 1}, {0, -2, -4}));
    check(near(character.position(), before + glm::vec3{0, 0, -distance}) &&
              near(character.body_yaw(), -36.0F),
          "third-person movement turns gradually while moving in the camera basis");
    check(near(character.look_pitch(), 0), "third-person movement restores a level look target");
    for (int i = 0; i < 3; ++i)
        apply(lc1::PlayerCharacterController::third_person({0, 1}, {0, 0, -1}));
    check(near(character.body_yaw(), 0), "turn reaches its target without overshoot");
    character.set_body_yaw(179);
    apply(lc1::PlayerCharacterController::third_person({0, 1}, {0.017452F, 0, 0.999848F}));
    check(near(character.body_yaw(), -179), "turn crosses the yaw seam by the short arc");
    character.set_body_yaw(0);
    apply({.body_direction = glm::vec3{1, 0, 0}});
    check(near(character.body_yaw(), -54), "AI facing requests use the same gradual turn");
    apply_character_intent(character, 0, world, {.body_direction = glm::vec3{-1, 0, 0}});
    check(near(character.body_yaw(), -54), "zero elapsed time does not turn the body");
    auto const stopped = character.position();
    apply(lc1::PlayerCharacterController::first_person(character, {}, {}));
    apply(lc1::PlayerCharacterController::third_person({}, {0, 0, -1}));
    check(near(character.position(), stopped),
          "neutral input from the UI/focus gate does not move");
}

void bound_player_controller()
{
    auto const world = make_world();
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    lc1::PlayerCharacterInput frame{.keyboard_enabled = true};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    auto controls = lc1::PlayerCharacterController::read_input(input, frame);
    lc1::PlayerCharacterController player_controller{controls};
    player.set_controller(&player_controller);
    auto *const controller = player.controller();

    devices.on_key(lc1::Key::W, true);
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, frame);
    player.update(0.1F, world);
    check(near(player.position(), world.spawn() + glm::vec3{0, 0, -player.walk_speed() * 0.1F}),
          "the installed player controller reads bound actions through Character update");

    auto const stopped = player.position();
    frame.keyboard_enabled = false;
    controls = lc1::PlayerCharacterController::read_input(input, frame);
    player.update(0.1F, world);
    check(near(player.position(), stopped), "the bound input gate is read on each update");

    frame.keyboard_enabled = true;
    frame.view_heading = {1, 0, 0};
    controls = lc1::PlayerCharacterController::read_input(input, frame);
    player.update(0.1F, world);
    check(player.controller() == controller &&
              near(player.position(), stopped + glm::vec3{player.walk_speed() * 0.1F, 0, 0}),
          "one binding follows later input frames and camera bases without replacing controllers");

    devices.begin_frame();
    devices.on_key(lc1::Key::W, false);
    input.update(devices);
    auto const before_release = player.position();
    controls = lc1::PlayerCharacterController::read_input(input, frame);
    player.update(0.1F, world);
    check(near(player.position(), before_release), "bound action releases stop movement");

    controls.movement = {0, -1};
    player.set_controller(nullptr);
    player.update(0.1F, world);
    check(!player.controller() && near(player.position(), before_release),
          "detaching a borrowed controller leaves the character without movement input");
    player.set_controller(&player_controller);
    player.update(0.1F, world);
    check(player.controller() == controller && !near(player.position(), before_release),
          "the caller-owned controller remains usable after detaching and rebinding");
}

void intent_rules()
{
    auto const world = make_world();
    auto make_character = [&] { return lc1::Character{world, {.position = world.spawn()}, {}}; };

    // Character, not the controller, chooses the speed that belongs to a sprint request.
    auto sprinter = make_character();
    apply_character_intent(sprinter, 0.1F, world, {.move = {0, -1}, .sprint = true});
    check(near(sprinter.position(), world.spawn() + glm::vec3{0, 0, -sprinter.run_speed() * 0.1F}),
          "sprint intent uses the character's run speed");

    // The same jump request is accepted only by the grounded state rule in Character.
    auto jumper = make_character();
    auto control = make_character();
    apply_character_intent(jumper, 0.01F, world, {.jump = true});
    apply_character_intent(control, 0.01F, world, {.jump = true});
    check(!jumper.on_ground(), "grounded character accepts a jump intent");
    apply_character_intent(jumper, 0.01F, world, {.jump = true});
    apply_character_intent(control, 0.01F, world, {});
    check(near(jumper.position(), control.position()) && !jumper.on_ground(),
          "airborne character rejects a second jump intent");

    // Ambient dialog requests are a character rule, so players and AI share it.
    auto idle = make_character();
    check(idle.accepts_ambient_requests(), "grounded idle character accepts ambient requests");
    apply_character_intent(idle, 0, world, {.move = {0, 1}});
    check(!idle.accepts_ambient_requests(), "moving character defers ambient requests");
    apply_character_intent(idle, 0, world, {.sprint = true});
    check(!idle.accepts_ambient_requests(), "sprinting character defers ambient requests");
    apply_character_intent(idle, 0, world, {.jump = true});
    check(!idle.accepts_ambient_requests(), "jumping character defers ambient requests");
    apply_character_intent(idle, 0.01F, world, {.jump = true});
    apply_character_intent(idle, 0, world, {});
    check(!idle.accepts_ambient_requests(), "airborne character defers ambient requests");

    auto intact = make_character();
    auto const before = intact.position();
    rejects(
        [&] {
            apply_character_intent(intact, 0.1F, world,
                                   {.move = {std::numeric_limits<float>::quiet_NaN(), 0}});
        },
        "nonfinite intent is rejected");
    check(intact.position() == before, "invalid intent is rejected before mutating the character");
}

void controller_intent_boundary()
{
    lc1::DialogSystem dialogs{"runtime/dialogs/catalog.yaml"};
    auto const world = make_world();
    lc1::Character npc{world, {.position = world.spawn()}, {}};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::DemoAiCharacterController controller{
        dialogs, character_lookup({&player}), std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn() + glm::vec3{4, 0, 0}}}};
    player.move(world, {1, 0, 0});
    auto const before = npc.position();
    controller.possess(npc);
    auto intent = controller.decide(0.1F);
    check(npc.position() == before, "an AI decision does not mutate the character");
    check(intent.swing_weapon, "the patrol can request a swing near its supplied player");
    check(intent.move != glm::vec2{} && intent.face_movement,
          "the patrol asks Character to move and turn toward its target");
    intent.swing_weapon = false;
    apply_character_intent(npc, 0.1F, world, intent);
    check(npc.position().x > before.x, "Character applies the AI's movement intent");
}

void patrol_swing_requests()
{
    lc1::DialogSystem dialogs{"runtime/dialogs/catalog.yaml"};
    auto const world = make_world();
    lc1::Character npc{world, {.position = world.spawn()}, {}};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::DemoAiCharacterController moving{
        dialogs, character_lookup({&player}), std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn() + glm::vec3{4, 0, 0}}}};
    moving.possess(npc);
    check(moving.decide(0.1F).swing_weapon, "a nearby player requests a swing");
    check(moving.decide(0.1F).swing_weapon,
          "remaining nearby continues requesting swings for Character to resolve");
    player.move(world, {4, 0, 0});
    check(!moving.decide(0.1F).swing_weapon, "leaving range does not request a swing");
    player.move(world, {-4, 0, 0});
    check(moving.decide(0.1F).swing_weapon, "reentering range requests a new swing");
    lc1::DemoAiCharacterController stationary{
        dialogs, character_lookup({&player}), std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn(), .wait_seconds = 2}}};
    stationary.possess(npc);
    check(stationary.decide(0.1F).swing_weapon, "single waypoint patrols can request a swing");
    lc1::DemoAiCharacterController waiting{
        dialogs, character_lookup({&player}), std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn(), .wait_seconds = 2}}};
    waiting.possess(npc);
    check(waiting.decide(0.1F).swing_weapon, "arriving at a waypoint does not suppress a swing");
    player.move(world, {4, 0, 0});
    waiting.decide(0.1F);
    player.move(world, {-4, 0, 0});
    check(waiting.decide(0.1F).swing_weapon, "waiting at a waypoint does not suppress a swing");
}

void concrete_ai_behaviors()
{
    lc1::DialogSystem dialogs{"runtime/dialogs/catalog.yaml"};
    auto const world = make_world();
    lc1::Party party{1, 1};
    lc1::CharacterInit config{};
    config.keyid = 1;
    config.party = &party;
    lc1::Character leader{world, {.position = world.spawn()}, config};
    config.keyid = 2;
    lc1::Character npc{world, {.position = world.spawn() + glm::vec3{1, 0, 0}}, config};
    party.restore_roster(&leader, {&npc}, {});
    auto const lookup = character_lookup({&leader, &npc});
    lc1::IdleAiCharacterController idle{dialogs, lookup};
    npc.set_controller(&idle);
    auto intent = idle.decide(0.1F);
    check(intent.move == glm::vec2{} && !intent.swing_weapon && !idle.patrolling(),
          "ordinary NPCs do not attack a nearby leader");
    party.command(leader, npc, lc1::CompanionOrder::Follow);
    check(!idle.decide(0.1F).swing_weapon, "following does not implicitly attack the leader");

    auto const path = std::vector<lc1::Waypoint>{{.position = npc.position()},
                                                 {.position = npc.position() + glm::vec3{4, 0, 0}}};
    lc1::PatrolAiCharacterController patrol{dialogs, lookup, path};
    npc.set_controller(&patrol);
    intent = patrol.decide(0.1F);
    check(intent.move != glm::vec2{} && !intent.swing_weapon && patrol.patrolling(),
          "ordinary patrols move without demo attacks");
    party.command(leader, npc, lc1::CompanionOrder::Wait);
    check(!patrol.patrolling() && patrol.decide(0.1F).move == glm::vec2{},
          "party orders stop the autonomous patrol");
    patrol.set_order(lc1::CompanionOrder::None);
    check(!patrol.companion_order() && !patrol.patrolling() &&
              patrol.decide(0.1F).move == glm::vec2{},
          "clearing an order stays idle rather than restoring a discarded patrol");

    lc1::DemoAiCharacterController demo{dialogs, lookup, std::array{&leader}, path};
    npc.set_controller(&demo);
    check(demo.decide(0.1F).swing_weapon, "demo attacks use explicit targets");
    demo.forget_action_target(leader);
    check(!demo.decide(0.1F).swing_weapon,
          "removing the last demo target does not fall back to attacking the leader");
    lc1::DemoAiCharacterController recruited{dialogs, lookup, std::array{&leader}, path};
    npc.set_controller(&recruited);
    party.command(leader, npc, lc1::CompanionOrder::Follow);
    check(!recruited.decide(0.1F).swing_weapon && !recruited.patrolling(),
          "a recruited demo NPC follows without attacking its leader");

    bool unimplemented = false;
    try {
        lc1::ScriptedAiCharacterController scripted{dialogs, lookup};
    }
    catch (lc1::Error const &error) {
        unimplemented =
            std::string_view{error.what()} == "ScriptedAiCharacterController: Unimplemented";
    }
    check(unimplemented, "scripted AI fails explicitly at construction before it can be installed");
    npc.set_controller(nullptr);
}

std::vector<lc1::Vertex> triangle()
{
    return {
        {.position = {0, 0, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        {.position = {1, 0, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        {.position = {0, 1, 0}, .normal = {0, 0, 1}, .uv = {0, 1}},
    };
}

void model_node_transforms()
{
    auto vertices = triangle();
    std::vector<std::uint32_t> indices{0, 1, 2};
    lc1::generate_tangents(vertices, indices);
    auto const rotation = glm::angleAxis(glm::radians(-90.0F), glm::vec3{1, 0, 0});
    lc1::scene::ModelData const model{
        std::vector<lc1::scene::Mesh>{lc1::scene::Mesh{vertices, indices}},
        {{.name = "Import",
          .transform = {.translation = {1, 2, 3}, .rotation = rotation, .scale = {2, 3, 4}}},
         {.name = "Geometry", .parent_index = 0, .mesh_index = 0}}};
    lc1::scene::ModelInstance const instance{model.definition()};
    auto const draws = instance.mesh_instances(glm::mat4{1});
    check(draws.size() == 1 && draws[0].mesh == 0, "import root expands its mesh child");
    auto const &matrix = draws[0].model_matrix;
    check(near(glm::vec3{matrix * glm::vec4{model.vertices()[0].position, 1}}, {1, 2, 3}) &&
              near(glm::vec3{matrix * glm::vec4{model.vertices()[1].position, 1}}, {3, 2, 3}) &&
              near(glm::vec3{matrix * glm::vec4{model.vertices()[2].position, 1}}, {1, 2, 0}),
          "import root applies unit, axis and origin correction once through the hierarchy");
    check(std::ranges::equal(model.vertices(), vertices) &&
              std::ranges::equal(model.indices(), indices),
          "node transforms preserve authored positions, normals, tangents, UVs and winding");
    lc1::scene::ModelInstance mirrored{model.definition()};
    mirrored.set_local_transform(0, {.rotation = rotation, .scale = {-2, 3, 4}});
    check(glm::determinant(glm::mat3{mirrored.mesh_instances(glm::mat4{1})[0].model_matrix}) < 0,
          "reflection remains in the draw matrix for normal and front-face handling");
    check(instance.local_transforms()[0].scale == glm::vec3{2, 3, 4},
          "instance correction does not mutate another instance or the shared asset");
    rejects([&] { mirrored.set_local_transform(0, {.scale = {1, 0, 1}}); },
            "singular node correction is rejected");
    rejects([] { lc1::scene::ModelData invalid{triangle(), {0, 1, 9}}; },
            "invalid model indices are rejected");
}

void debug_flight()
{
    auto data = make_world_data();
    data.blocks.push_back({{-10, 2, -10}, {10, 2.05F, 10}});
    lc1::Continent world{std::move(data)};
    lc1::Character character{world, {.position = {0, 0, 0}}, {}};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    lc1::PlayerControls controls;
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    devices.on_key(lc1::Key::P, true);
    devices.on_key(lc1::Key::Space, true);
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    character.update(1, world);
    check(character.debug_flying() && !character.on_ground() && character.position().y > 4,
          "P enables flight and held Space ascends through a solid ceiling instead of jumping");
    devices.begin_frame();
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    auto const height = character.position().y;
    character.update(1, world);
    check(character.debug_flying() && near(character.position().y, height * 2),
          "holding P does not toggle repeatedly and holding Space keeps ascending");
    controls = {};
    character.update(1, world);
    auto const hover = character.position();
    character.update(1, world);
    check(character.position() == hover,
          "released or UI-gated flight input hovers without gravity");
    controls.view.keyboard_enabled = true;
    controls.movement = {1, 0};
    controls.flight_vertical = -1;
    character.update(2, world);
    check(character.position().x > 5.1F && near(character.position().y, 0),
          "debug flight crosses walls and descends through ceilings without a collision volume");
    for (auto const multiplier : {0.1F, 1.0F, 100.0F}) {
        controls = {};
        controls.view.keyboard_enabled = true;
        controls.movement = {1, 0};
        controls.flight_vertical = 1;
        controls.debug_flight_speed = multiplier;
        auto const before = character.position();
        character.update(0.01F, world);
        auto const displacement = character.position() - before;
        auto const expected = character.walk_speed() * multiplier * 0.01F;
        check(near(displacement.x, expected) && near(displacement.y, expected),
              "debug flight multiplier scales both horizontal travel and ascent at both limits");
    }
    controls = {.flight_vertical = 1};
    character.update(1, world);
    auto const airborne = character.position().y;
    controls = {.toggle_debug_flight = true};
    character.update(0, world);
    check(!character.debug_flying(), "P toggles flight off");
    controls = {};
    character.update(0.1F, world);
    check(character.position().y < airborne,
          "leaving flight resumes gravity with fresh motion state");
}

void prone_toggle()
{
    auto data = make_world_data();
    data.blocks.push_back({{1, 0.6F, -1}, {4, 0.8F, 1}});
    lc1::Continent world{std::move(data)};
    lc1::CharacterInit config{.keyid = 44};
    config.model.path = "models/remiel-swimsuit/remiel.glb";
    lc1::Character character{world, {.position = {0, 0, 0}}, config};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::Z, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    check(controls.toggle_prone, "Z requests prone toggle");
    check(!lc1::PlayerCharacterController::read_input(input, {}).toggle_prone,
          "keyboard gate blocks prone toggle");
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    character.update(0.35F, world);
    check(near(character.prone_amount(), 0.5F), "prone transition is gradual");
    controls = {};
    character.update(0.35F, world);
    check(near(character.prone_amount(), 1) && near(character.height(), 1.8F * 0.22F),
          "prone persists after the input edge and lowers collision height");
    controls.jump = controls.sprint = true;
    character.update(0.1F, world);
    check(character.on_ground() && !character.running(), "prone blocks jumping and sprinting");
    character.move(world, {2, 0, 0});
    controls = {};
    controls.toggle_prone = true;
    character.update(0.01F, world);
    controls = {};
    character.update(1, world);
    check(character.prone_amount() > 0 && character.height() <= 0.6F,
          "prone cannot stand through a low ceiling");
    character.move(world, {-2, 0, 0});
    controls.crouch = true;
    character.update(1, world);
    check(near(character.prone_amount(), 0) && near(character.crouch_amount(), 1),
          "leaving prone returns to the held crouch stance");
}

void remiel_point_input()
{
    auto const world = make_world();
    lc1::CharacterInit config{.keyid = 44};
    config.model.path = "models/remiel-swimsuit/remiel.glb";
    lc1::Character character{world, {.position = {0, 0, 0}}, config};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::MouseLeft, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.mouse_enabled = true});
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    check(controller.decide(0).point && !controller.decide(0).swing_weapon,
          "Remiel left click requests pointing instead of weapon use");
    controls.point_direction = glm::normalize(glm::vec3{1, 1, -1});
    character.update(0, world);
    check(character.pointing() && near(character.point_direction(), controls.point_direction),
          "camera direction including pitch reaches character pointing state");
    controls = lc1::PlayerCharacterController::read_input(input, {.mouse_enabled = false});
    character.update(0, world);
    check(!character.pointing(), "mouse capture gate clears held pointing");
    controls = {};
    character.update(0, world);
    check(!character.pointing(), "released input restores the hand");
}

void remiel_secondary_motion()
{
    lc1::scene::ModelDefinition model{
        0,
        {{.name = "Root"},
         {.name = "左胸", .parent_index = 0, .transform = {.translation = {1, 2, 0}}},
         {.name = "右胸", .parent_index = 0, .transform = {.translation = {-1, 2, 0}}},
         {.name = "左胸補助", .parent_index = 0},
         {.name = "右胸補助", .parent_index = 0}}};
    auto simulate = [&](float dt, float scale) {
        lc1::scene::ModelInstance pose{model};
        lc1::RemielMotion motion{model};
        auto world = glm::scale(glm::mat4{1}, glm::vec3{scale});
        motion.update(pose, world, dt, false, false);
        world[3].x = scale * 0.01F;
        motion.restore(pose);
        motion.update(pose, world, dt, false, false);
        auto const displaced = pose.local_transforms()[1].translation.x;
        check(displaced < 1, "chest initially lags behind body movement");
        check(pose.local_transforms()[3].translation.x < 0,
              "weighted auxiliary joint follows the soft tissue");
        bool overshot = false;
        for (int i = 0; i < static_cast<int>(5 / dt); ++i) {
            motion.restore(pose);
            motion.update(pose, world, dt, false, false);
            auto const x = pose.local_transforms()[1].translation.x;
            overshot = overshot || x > 1.0001F;
            check(std::abs(x - 1) <= 0.7501F, "secondary motion stays within its local bound");
        }
        check(overshot && near(pose.local_transforms()[1].translation.x, 1),
              "underdamped motion rebounds and settles at rest");
        auto const before = pose.local_transforms()[1].translation;
        motion.restore(pose);
        motion.update(pose, world, 0, false, false);
        check(near(before, pose.local_transforms()[1].translation),
              "zero delta preserves the pose");
        world[3].x += scale * 100;
        motion.restore(pose);
        motion.update(pose, world, dt, false, false);
        check(near(pose.local_transforms()[1].translation.x, 1), "teleports reset spring inertia");
        return displaced;
    };
    auto const normal = simulate(1.0F / 60, 1);
    check(near(normal, simulate(1.0F / 60, 100)), "giant scale preserves relative softness");
    simulate(1.0F / 30, 1);
    simulate(1.0F / 144, 1);
}

void leg_height_proportions()
{
    lc1::scene::ModelDefinition model{
        0,
        {{.name = "Import", .transform = {.scale = {2, 2, 2}}},
         {.name = "腰", .parent_index = 0, .transform = {.translation = {0, 10, 0}}},
         {.name = "下半身", .parent_index = 1},
         {.name = "Foot", .parent_index = 2, .transform = {.translation = {0, -10, 0}}},
         {.name = "Head", .parent_index = 1, .transform = {.translation = {0, 5, 0}}}}};
    lc1::scene::ModelInstance pose{model};
    lc1::scene::ModelInstance const other{model};
    lc1::apply_remiel_leg_height(pose, 2);
    auto const matrices = pose.model_matrices();
    check(near(glm::vec3{matrices[3][3]}, {0, 0, 0}) &&
              near(glm::vec3{matrices[1][3]}, {0, 40, 0}) &&
              near(glm::vec3{matrices[4][3]}, {0, 50, 0}),
          "leg height stretches around the feet and raises the upper body in imported coordinates");
    check(near(glm::length(glm::vec3{matrices[4][1]}), 2) &&
              near(glm::length(glm::vec3{matrices[2][0]}), 2) &&
              near(other.local_transforms()[1].translation.y, 10),
          "leg height preserves torso proportions, lower-body width and other model instances");
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    rejects([&] { character.set_proportions(world, {.scale = 0}); }, "zero body scale is rejected");
    rejects(
        [&] {
            character.set_proportions(
                world, {.leg_height_scale = std::numeric_limits<float>::quiet_NaN()});
        },
        "nonfinite leg scale is rejected");
    check(character.proportions() == lc1::CharacterProportions{},
          "invalid proportions leave the character unchanged");

    check(character.set_proportions(world, {.scale = 2, .leg_height_scale = 1.5F}),
          "resizing succeeds when the complete body fits");
    auto const accepted = character.proportions();
    auto const feet = character.position();
    check(!character.set_proportions(world, {.scale = 20}), "growth into a nearby wall is refused");
    check(character.proportions() == accepted && character.position() == feet,
          "blocked growth preserves both proportions and feet");
    character.update(1.0F / 60, world);
    character.move(world, {0.1F, 0, 0});
    check(character.set_proportions(world, {.scale = 0.5F}), "shrinking remains possible");

    lc1::Character edge{world, {.position = {15.5F, 0, 0}}, {}};
    check(!edge.set_proportions(world, {.scale = 2}),
          "growth beyond the continent boundary is refused");
    edge.update(1.0F / 60, world);

    auto data = make_world_data();
    data.blocks.push_back({{-2, 2, -2}, {2, 2.2F, 2}});
    lc1::Continent covered{std::move(data)};
    lc1::Character under_roof{covered, {.position = {0, 0, 0}}, {}};
    check(!under_roof.set_proportions(covered, {.leg_height_scale = 2}),
          "leg growth into a ceiling is refused");
    under_roof.update(1.0F / 60, covered);

    lc1::Character crouched{covered, {.position = {0, 0, 0}}, {}, {}, {}, 1};
    check(crouched.set_proportions(covered, {.scale = 1.2F}),
          "resizing uses the current crouched collision height");
    crouched.update(1.0F / 60, covered);
}

} // namespace

int main(int argc, char **argv)
{
    try {
        if (argc == 2 && std::string_view{argv[1]} == "--villager-activity") {
            villager_activity();
            return EXIT_SUCCESS;
        }
        debug_flight();
        prone_toggle();
        remiel_point_input();
        remiel_secondary_motion();
        leg_height_proportions();
        blacksmith_forging();
        crouching();
        dialog_script_validation();
        recruitment_dialog();
        companion_orders();
        jumping();
        long_frame_platform_motion();
        ceiling_collision();
        motion_configuration();
        height_and_support();
        pose_and_movement();
        player_controllers();
        bound_player_controller();
        intent_rules();
        controller_intent_boundary();
        patrol_swing_requests();
        concrete_ai_behaviors();
        model_node_transforms();
        std::cout << "character tests passed\n";
        return EXIT_SUCCESS;
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
