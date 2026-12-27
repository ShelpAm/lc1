#include "character-input.hpp"
#include "character-lookup.hpp"
#include "character/fixture.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/ai/melee.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/idle-ai-character-controller.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/character/scripted-ai-character-controller.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/world/melee.hpp"
#include "support/fixtures.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace tests {
void player_controllers()
{
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    float const distance = character.walk_speed() * 0.1F;
    auto apply = [&](lc1::CharacterIntent const &intent) {
        apply_character_intent(character, 0.1F, world, intent);
    };
    apply(lc1::PlayerCharacterController::direct(character, {0, 1}, {1800, -1200}));
    check(near(character.position(), world.spawn() + glm::vec3{distance, 0, 0}),
          "first-person movement follows mouse yaw but stays horizontal at high pitch");
    check(near(character.body_heading(), {1, 0, 0}) && near(character.look_pitch(), 60),
          "mouse right turns right and mouse up looks up");
    auto const facing = character.body_heading();
    auto const ahead = character.position();
    apply(lc1::PlayerCharacterController::direct(character, {0, -1}, {}));
    auto const back = character.position() - ahead;
    check(back.x < 0 && -back.x < distance && near(back.y, 0) && near(back.z, 0) &&
              near(character.body_heading(), facing),
          "walking backward is slower than advancing and preserves the facing");
    auto const after_back = character.position();
    apply(lc1::PlayerCharacterController::direct(character, {1, 0}, {}));
    auto const side = character.position() - after_back;
    check(side.z > 0 && side.z < distance && near(side.x, 0) && near(side.y, 0) &&
              near(character.body_heading(), facing),
          "first-person strafe takes a shorter step along the horizontal right vector");
    auto const after_side = character.position();
    apply(lc1::PlayerCharacterController::direct(character, {1, -1}, {}));
    auto const diagonal = glm::distance(character.position(), after_side);
    check(glm::length(back) < diagonal && diagonal < glm::length(side),
          "a diagonal retreat is faster than backing straight up but slower than strafing");
    auto const before = character.position();
    apply(lc1::PlayerCharacterController::oblique({0, 1}, {0, -2, -4}));
    check(near(character.position(), before + glm::vec3{0, 0, -distance}) &&
              near(character.body_yaw(), -36.0F),
          "oblique movement turns gradually while moving in the camera basis");
    check(near(character.look_pitch(), 0), "oblique movement restores a level look target");
    for (int i = 0; i < 3; ++i)
        apply(lc1::PlayerCharacterController::oblique({0, 1}, {0, 0, -1}));
    check(near(character.body_yaw(), 0), "turn reaches its target without overshoot");
    character.set_body_yaw(179);
    apply(lc1::PlayerCharacterController::oblique({0, 1}, {0.017452F, 0, 0.999848F}));
    check(near(character.body_yaw(), -179), "turn crosses the yaw seam by the short arc");
    character.set_body_yaw(0);
    apply({.body_direction = glm::vec3{1, 0, 0}});
    check(near(character.body_yaw(), -54), "AI facing requests use the same gradual turn");
    apply_character_intent(character, 0, world, {.body_direction = glm::vec3{-1, 0, 0}});
    check(near(character.body_yaw(), -54), "zero elapsed time does not turn the body");
    auto const stopped = character.position();
    apply(lc1::PlayerCharacterController::direct(character, {}, {}));
    apply(lc1::PlayerCharacterController::oblique({}, {0, 0, -1}));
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
    check(near(player.position(), world.spawn() + glm::vec3{0, 0, -player.run_speed() * 0.1F}),
          "the installed player controller reads bound actions through Character update");

    auto const after_run = player.position();
    devices.begin_frame();
    devices.on_key(lc1::Key::CapsLock, true);
    input.update(devices);
    check(input.pressed(lc1::GameAction::ToggleWalk), "Caps Lock toggles walking");
    controls = lc1::PlayerCharacterController::read_input(input, frame, true);
    player.update(0.1F, world);
    check(near(player.position(), after_run + glm::vec3{0, 0, -player.walk_speed() * 0.1F}) &&
              !player.running(),
          "walk mode slows movement");

    auto const after_walk = player.position();
    devices.begin_frame();
    devices.on_key(lc1::Key::CapsLock, false);
    devices.on_key(lc1::Key::LeftShift, true);
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, frame, true);
    player.update(0.1F, world);
    check(near(player.position(), after_walk + glm::vec3{0, 0, -player.sprint_speed() * 0.1F}) &&
              near(player.horizontal_speed(), player.sprint_speed()) &&
              player.sprint_speed() > player.run_speed() &&
              player.run_speed() > player.walk_speed(),
          "Shift takes precedence over walk mode and sprints faster than the default run");
    devices.begin_frame();
    devices.on_key(lc1::Key::LeftShift, false);
    input.update(devices);
    check(lc1::PlayerCharacterController::read_input(input, frame, true).gait == lc1::Gait::Walk,
          "releasing Shift restores walk mode");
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
              near(player.position(), stopped + glm::vec3{player.run_speed() * 0.1F, 0, 0}),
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

    player.set_body_yaw(0);
    for (auto mode : {lc1::ViewMode::FirstPerson, lc1::ViewMode::ThirdPerson}) {
        controls.view.mode = mode;
        for (auto move : {glm::vec2{1, 0}, glm::vec2{0, -1}, glm::vec2{-1, -1}}) {
            controls.movement = move;
            controls.gait = lc1::Gait::Run;
            player.update(.1F, world);
            auto const velocity = player.velocity();
            check(
                player.horizontal_speed() > 0 && player.horizontal_speed() < player.run_speed() &&
                    near(glm::normalize(velocity), glm::normalize(glm::vec3{move.x, 0, -move.y})) &&
                    near(player.body_yaw(), 0),
                "a strafe or retreat keeps its direction at a reduced run speed");
            auto const stamina = player.stamina().current();
            controls.gait = lc1::Gait::Sprint;
            player.update(.1F, world);
            check(near(player.velocity(), velocity) && near(player.body_yaw(), 0) &&
                      player.stamina().current() >= stamina,
                  "holding Sprint while strafing or retreating keeps Run and saves stamina");
        }
        controls.movement = {0, 1};
        auto const stamina = player.stamina().current();
        player.update(.1F, world);
        check(near(player.velocity(), {0, 0, -player.sprint_speed()}) &&
                  player.stamina().current() < stamina,
              "forward Sprint still reaches full speed and spends stamina");
    }
    controls.view = {.keyboard_enabled = true, .mode = lc1::ViewMode::Oblique};
    controls.movement = {0, -1};
    player.update(.1F, world);
    check(near(player.velocity(), {0, 0, player.sprint_speed()}) && !near(player.body_yaw(), 0),
          "oblique movement sprints at full speed while turning toward the requested direction");
}

void sprint_stamina()
{
    auto const world = make_world();
    lc1::Character actor{world,
                         {.position = world.spawn()},
                         {.settings = {.sprint_seconds = .5F,
                                       .sprint_resume_fraction = .5F,
                                       .stamina_recovery_per_second = 1.F}}};
    lc1::CharacterIntent const sprint{.move = {0, -1}, .gait = lc1::Gait::Sprint};
    apply_character_intent(actor, .25F, world, sprint);
    check(near(actor.stamina().current(), .5F) &&
              near(actor.horizontal_speed(), actor.sprint_speed()),
          "sprinting spends stamina");
    apply_character_intent(actor, .25F, world, sprint);
    check(near(actor.stamina().current(), 0), "sprinting depletes stamina");
    for (int i = 0; i < 2; ++i) {
        apply_character_intent(actor, .25F, world, sprint);
        check(near(actor.horizontal_speed(), actor.run_speed()),
              "held sprint falls back to running until sufficiently rested");
    }
    apply_character_intent(actor, .25F, world, sprint);
    check(near(actor.horizontal_speed(), actor.sprint_speed()), "sprinting resumes after recovery");
    apply_character_intent(actor, 1.F, world, {.gait = lc1::Gait::Sprint});
    check(near(actor.stamina().current(), 1), "holding sprint at rest recovers up to full stamina");
}

void charge_stamina()
{
    auto const world = make_world();
    lc1::DialogSystem dialogs{dialog_catalog};
    lc1::Character soldier{world,
                           {.position = world.spawn()},
                           {.keyid = 1,
                            .settings = {.ai_acceleration = 20,
                                         .ai_braking = 20,
                                         .sprint_seconds = 1.F,
                                         .sprint_resume_fraction = .5F,
                                         .stamina_recovery_per_second = .25F}}};
    lc1::Character target{world, {.position = world.spawn() + glm::vec3{0, 0, -12}}, {.keyid = 2}};
    lc1::AiContext bindings{dialogs, character_lookup({&soldier, &target})};
    lc1::IdleAiCharacterController ai{bindings};
    soldier.set_controller(&ai);
    lc1::WorldCollision const collision{world};
    auto charge = [&] {
        auto const intent = lc1::ai::melee(soldier, target, nullptr, collision,
                                           lc1::CombatResponse::Fight, {.charge = true});
        soldier.execute(intent, .25F, world);
    };
    charge();
    check(near(soldier.horizontal_speed(), soldier.run_speed()) &&
              near(soldier.stamina().current(), 1.F),
          "a distant charge saves stamina for the final approach");
    target.execute({.move = {0, -1}, .gait = lc1::Gait::Run}, .1F, world);
    auto const chase =
        lc1::ai::melee(soldier, target, nullptr, collision, lc1::CombatResponse::Fight, {});
    check(chase.gait == lc1::Gait::Sprint,
          "an equally fast runner can be chased down beyond the charge distance");
    // The target runs just ahead so the charge continues through exhaustion.
    target.move(world, soldier.position() + glm::vec3{0, 0, -3} - target.position());
    for (int i = 0; i < 4; ++i) {
        charge();
        check(near(soldier.horizontal_speed(), soldier.sprint_speed()),
              "a rested soldier sprints on the final approach");
        target.execute({.move = {0, -1}, .gait = lc1::Gait::Sprint}, .25F, world);
    }
    check(soldier.stamina().exhausted(), "a sustained charge depletes stamina");
    charge();
    check(near(soldier.horizontal_speed(), soldier.run_speed()) && soldier.stamina().current() > 0,
          "repeated charge orders cannot bypass exhaustion");
}

void intent_rules()
{
    auto const world = make_world();
    auto make_character = [&] { return lc1::Character{world, {.position = world.spawn()}, {}}; };

    // Character, not the controller, chooses the speed that belongs to a sprint request.
    auto sprinter = make_character();
    apply_character_intent(sprinter, 0.1F, world, {.move = {0, -1}, .gait = lc1::Gait::Sprint});
    check(
        near(sprinter.position(), world.spawn() + glm::vec3{0, 0, -sprinter.sprint_speed() * 0.1F}),
        "sprint intent uses the character's sprint speed");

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
    apply_character_intent(idle, 0, world, {.gait = lc1::Gait::Sprint});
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
    lc1::DialogSystem dialogs{dialog_catalog};
    auto const world = make_world();
    lc1::Character npc{world, {.position = world.spawn()}, {}};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::AiContext bindings{dialogs, character_lookup({&player})};
    lc1::DemoAiCharacterController controller{
        bindings, std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn() + glm::vec3{4, 0, 0}}},
        0.5F};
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

void patrol_round_trip()
{
    auto const world = make_world();
    lc1::DialogSystem dialogs{dialog_catalog};
    auto const home = world.spawn();
    auto const turn = home + glm::vec3{0, 0, -8};
    lc1::Character npc{world, {.position = home}, {.keyid = 101}};
    constexpr float arrival = 0.5F;
    lc1::AiContext bindings{dialogs, character_lookup({&npc})};
    lc1::PatrolAiCharacterController patrol{
        bindings,
        {{.position = home, .wait_seconds = 1}, {.position = turn, .wait_seconds = 1}},
        arrival};
    npc.set_controller(&patrol);
    bool visited = false;
    for (int tick = 0; tick < 60 * 20; ++tick) {
        npc.update(1.0F / 60, world);
        visited |= glm::distance(npc.position(), turn) <= arrival;
        if (visited && glm::distance(npc.position(), home) <= arrival)
            break;
    }
    npc.set_controller(nullptr);
    check(visited, "patrol reaches the destination within its arrival radius");
    check(glm::distance(npc.position(), home) <= arrival, "patrol returns to its first waypoint");
}

void patrol_swing_requests()
{
    lc1::DialogSystem dialogs{dialog_catalog};
    auto const world = make_world();
    lc1::Character npc{world, {.position = world.spawn()}, {}};
    lc1::Character player{world, {.position = world.spawn()}, {}};
    lc1::AiContext bindings{dialogs, character_lookup({&player})};
    lc1::DemoAiCharacterController moving{
        bindings, std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn() + glm::vec3{4, 0, 0}}},
        0.5F};
    moving.possess(npc);
    check(moving.decide(0.1F).swing_weapon, "a nearby player requests a swing");
    check(moving.decide(0.1F).swing_weapon,
          "remaining nearby continues requesting swings for Character to resolve");
    player.move(world, {4, 0, 0});
    check(!moving.decide(0.1F).swing_weapon, "leaving range does not request a swing");
    player.move(world, {-4, 0, 0});
    check(moving.decide(0.1F).swing_weapon, "reentering range requests a new swing");
    lc1::DemoAiCharacterController stationary{
        bindings, std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn(), .wait_seconds = 2}}, 0.5F};
    stationary.possess(npc);
    check(stationary.decide(0.1F).swing_weapon, "single waypoint patrols can request a swing");
    lc1::DemoAiCharacterController waiting{
        bindings, std::array{&player},
        std::vector<lc1::Waypoint>{{.position = world.spawn()},
                                   {.position = world.spawn(), .wait_seconds = 2}},
        0.5F};
    waiting.possess(npc);
    check(waiting.decide(0.1F).swing_weapon, "arriving at a waypoint does not suppress a swing");
    player.move(world, {4, 0, 0});
    waiting.decide(0.1F);
    player.move(world, {-4, 0, 0});
    check(waiting.decide(0.1F).swing_weapon, "waiting at a waypoint does not suppress a swing");
}

void melee_defense()
{
    using namespace lc1;
    auto const world = make_world();
    WorldCollision const collision{world};
    DialogSystem dialogs{dialog_catalog};
    Equipment shield{9, EquipmentType::Shield, {}};
    MeleeWeapon sword{1001, {.attack = 10, .range = 1.5F}};
    Character enemy{world,
                    {.position = world.spawn() + glm::vec3{0, 0, -1}, .rotation = {0, 180, 0}},
                    {.keyid = 3, .main_hand = &sword}};
    Character guard{
        world,
        {.position = world.spawn()},
        {.keyid = 1, .equipment = {{EquipmentType::Shield, &shield}}, .main_hand = &sword}};
    Character duelist{world, {.position = world.spawn()}, {.keyid = 2, .main_hand = &sword}};
    lc1::AiContext bindings{dialogs, character_lookup({&enemy})};
    IdleAiCharacterController defense{bindings};
    IdleAiCharacterController evade{bindings};
    guard.set_controller(&defense);
    duelist.set_controller(&evade);
    apply_character_intent(enemy, .05F, world,
                           {.swing_weapon = true, .attack_direction = AttackDirection::Thrust});
    guard.execute(lc1::ai::melee(guard, enemy, &sword, collision, CombatResponse::Fight, {}), .05F,
                  world);
    check(!guard.melee().sequence() && guard.guard() == GuardDirection::Low &&
              guard.blocks_melee(enemy.position(), AttackDirection::Thrust),
          "guard keeps the shield facing an incoming strike");
    duelist.execute(
        lc1::ai::melee(duelist, enemy, &sword, collision, CombatResponse::Fight, {.training = 1}),
        .05F, world);
    check(!duelist.melee().sequence() && std::abs(duelist.velocity().x) > 0,
          "unshielded duelist steps across the thrust");
    enemy.update(.3F, world);
    std::array<Character *, 1> targets{&guard};
    lc1::resolve_melee(enemy, targets, world);
    check(!guard.hit_sequence(), "shield stops the incoming blade");
    guard.execute(lc1::ai::melee(guard, enemy, &sword, collision, CombatResponse::Fight, {}), .05F,
                  world);
    check(guard.melee().sequence() && guard.melee().direction() == AttackDirection::Overhead,
          "guard counters an exposed opponent during recovery");
}

void melee_skill()
{
    using namespace lc1;
    auto const world = make_world();
    WorldCollision const collision{world};
    MeleeWeapon sword{1001, {.attack = 10, .range = 1.5F}};
    auto decide = [&](int level, AttackDirection attack, MeleeContext context = {}) {
        Character enemy{world,
                        {.position = world.spawn() + glm::vec3{0, 0, -1}, .rotation = {0, 180, 0}},
                        {.keyid = 2, .main_hand = &sword}};
        Character fighter{
            world, {.position = world.spawn()}, {.keyid = 1, .level = level, .main_hand = &sword}};
        enemy.execute({.swing_weapon = true, .attack_direction = attack}, .05F, world);
        return ai::melee(fighter, enemy, &sword, collision, CombatResponse::Fight, context);
    };
    auto const rush = decide(1, AttackDirection::Thrust);
    auto const parry = decide(2, AttackDirection::Thrust);
    auto const evade = decide(4, AttackDirection::Thrust);
    check(rush.swing_weapon && !rush.guard && rush.move == glm::vec2{},
          "an inexperienced fighter can race the windup");
    check(parry.guard == GuardDirection::Low && !parry.swing_weapon && parry.move == glm::vec2{},
          "a more experienced fighter guards the same thrust");
    check(!evade.guard && !evade.swing_weapon && std::abs(evade.move.x) > std::abs(evade.move.y) &&
              evade.gait == Gait::Run,
          "a skilled mobile fighter steps off the line instead");
    check(decide(4, AttackDirection::Left).guard == GuardDirection::Right &&
              decide(4, AttackDirection::Right).guard == GuardDirection::Left,
          "a veteran changes guard to meet a horizontal sweep");
    check(decide(4, AttackDirection::Overhead, {.hold_position = true}).guard ==
              GuardDirection::High,
          "a fighter ordered to hold blocks instead of sidestepping");
    check(std::abs(decide(1, AttackDirection::Thrust, {.training = 1}).move.x) > 0,
          "formation training also improves footwork");
}

void melee_dodge_space()
{
    using namespace lc1;
    auto data = make_world_data();
    auto const origin = data.spawn;
    data.blocks = {{{origin.x - 1, 0, origin.z - 2}, {origin.x - .55F, 3, origin.z + 2}},
                   {{origin.x + .55F, 0, origin.z - 2}, {origin.x + 1, 3, origin.z + 2}}};
    Continent corridor{std::move(data)};
    auto const open = make_world();
    MeleeWeapon sword{1001, {.attack = 10, .range = 1.5F}};
    Character enemy{open,
                    {.position = origin + glm::vec3{0, 0, -1}, .rotation = {0, 180, 0}},
                    {.keyid = 2, .main_hand = &sword}};
    Character fighter{open, {.position = origin}, {.keyid = 1, .level = 2}};
    enemy.execute({.swing_weapon = true, .attack_direction = AttackDirection::Thrust}, .05F, open);
    auto decide = [&](Continent const &map) {
        return ai::melee(fighter, enemy, nullptr, WorldCollision{map}, CombatResponse::Fight, {});
    };
    check(std::abs(decide(open).move.x) > 0,
          "an outmatched unarmed fighter tries to evade a thrust");
    auto const blocked = decide(corridor);
    check(blocked.guard == GuardDirection::Low && blocked.move == glm::vec2{} &&
              !blocked.swing_weapon,
          "blocked footwork falls back to the matching guard");
}

void melee_footwork()
{
    using namespace lc1;
    auto const world = make_world();
    WorldCollision const collision{world};
    DialogSystem dialogs{dialog_catalog};
    MeleeWeapon sword{1001, {.attack = 10, .range = 1.5F}};
    Character enemy{world,
                    {.position = world.spawn() + glm::vec3{0, 0, -1}, .rotation = {0, 180, 0}},
                    {.keyid = 3}};
    Character fighter{world, {.position = world.spawn()}, {.keyid = 1, .main_hand = &sword}};
    lc1::AiContext bindings{dialogs, character_lookup({&enemy})};
    IdleAiCharacterController ai{bindings};
    fighter.set_controller(&ai);
    auto decide = [&](MeleeContext context) {
        return lc1::ai::melee(fighter, enemy, &sword, collision, CombatResponse::Fight, context);
    };
    auto const flank = decide({.approach = {0, 0, -1}, .attackers = 1});
    auto const other = decide({.approach = {0, 0, -1}, .attackers = 2});
    check(flank.move.x * other.move.x < 0 && !flank.swing_weapon && !other.swing_weapon &&
              flank.gait == Gait::Walk && other.gait == Gait::Walk,
          "two reinforcements split around a teammate attacking from the front");
    auto const hold = decide({.approach = {0, 0, -1}, .attackers = 1, .hold_position = true});
    check(hold.swing_weapon && hold.move == glm::vec2{}, "strict orders preclude flanking");
    fighter.execute(hold, .6F, world);
    auto const space = decide({});
    check(space.move.y > 0 && space.body_direction->z < 0 && space.gait == Gait::Walk,
          "a longer weapon backs out of punching range while recovering");
}

void melee_crossing()
{
    using namespace lc1;
    auto const world = make_world();
    WorldCollision const collision{world};
    DialogSystem dialogs{dialog_catalog};
    MeleeWeapon sword{1001, {.attack = 10, .range = 1.5F}};
    Character fighter{world, {.position = world.spawn()}, {.keyid = 1, .main_hand = &sword}};
    lc1::AiContext bindings{dialogs, character_lookup({})};
    IdleAiCharacterController ai{bindings};
    fighter.set_controller(&ai);
    for (float side : {-1.F, 1.F}) {
        Character enemy{world, {.position = world.spawn() + glm::vec3{0, 0, -1}}, {.keyid = 2}};
        apply_character_intent(enemy, .05F, world, {.move = {side, 0}});
        auto const strike =
            lc1::ai::melee(fighter, enemy, &sword, collision, CombatResponse::Fight, {});
        check(strike.swing_weapon && strike.attack_direction == (side > 0 ? AttackDirection::Left
                                                                          : AttackDirection::Right),
              "a lateral cut follows the direction of a crossing target");
        auto const safe = lc1::ai::melee(fighter, enemy, &sword, collision, CombatResponse::Fight,
                                         {.nearby_ally = true});
        check(safe.attack_direction == AttackDirection::Thrust,
              "a nearby ally rules out a wide swing");
    }
}

void concrete_ai_behaviors()
{
    lc1::DialogSystem dialogs{dialog_catalog};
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
    lc1::AiContext bindings{dialogs, lookup};
    lc1::IdleAiCharacterController idle{bindings};
    npc.set_controller(&idle);
    lc1::WorldCollision const collision{world};
    lc1::Character far{world, {.position = npc.position() + glm::vec3{0, 0, -6}}, {}};
    auto pursue = [&](lc1::Character const &target, lc1::MeleeContext context = {}) {
        return lc1::ai::melee(npc, target, nullptr, collision, lc1::CombatResponse::Fight, context);
    };
    check(pursue(far).gait == lc1::Gait::Run, "pursuit uses Run");
    check(pursue(far, {.charge = true}).gait == lc1::Gait::Sprint, "charge uses Sprint");
    auto const flee = lc1::ai::melee(npc, far, nullptr, collision, lc1::CombatResponse::Flee, {});
    check(flee.gait == lc1::Gait::Sprint && flee.move.y > 0 && flee.body_direction &&
              flee.body_direction->z > 0,
          "a fleeing fighter turns and sprints away from the threat");
    far.execute({.move = {0, -1}}, .1F, world);
    check(pursue(far).gait == lc1::Gait::Run, "walking away does not trigger a sprint");
    far.execute({.move = {0, -1}, .gait = lc1::Gait::Run}, .1F, world);
    check(pursue(far).gait == lc1::Gait::Sprint, "a pursuer sprints to catch a retreating runner");
    far.execute({.move = {1, 0}, .gait = lc1::Gait::Run}, .1F, world);
    check(pursue(far).gait == lc1::Gait::Run,
          "pursuit eases when the runner turns across the path");
    lc1::Character close{
        world,
        {.position =
             npc.position() + glm::vec3{0, 0, -npc.unarmed_reach() - far.half_width() - .2F}},
        {}};
    auto const approach = pursue(close, {.charge = true});
    check(approach.move != glm::vec2{} && approach.gait == lc1::Gait::Sprint &&
              approach.remaining_distance && *approach.remaining_distance < 1.F,
          "charge supplies braking distance without forcing a walk");
    for (int i = 0; i < 30; ++i)
        npc.execute(pursue(far), 1.F / 60, world);
    auto const forward_speed = npc.velocity().z;
    lc1::Character behind{world, {.position = npc.position() + glm::vec3{0, 0, 6}}, {}};
    npc.execute(pursue(behind), 1.F / 60, world);
    check(forward_speed < npc.velocity().z && npc.velocity().z < 0,
          "reversing brakes before moving backwards");
    npc.update(1.F / 60, world);
    check(npc.moving() && npc.horizontal_speed() < -forward_speed,
          "stopping retains some momentum");
    for (int i = 0; i < 30; ++i)
        npc.update(1.F / 60, world);
    check(!npc.moving(), "braking brings the character to rest");
    auto intent = idle.decide(0.1F);
    check(intent.move == glm::vec2{} && !intent.swing_weapon && !idle.patrolling(),
          "ordinary NPCs do not attack a nearby leader");
    party.command(leader, npc, lc1::CompanionOrder::Follow);
    check(!idle.decide(0.1F).swing_weapon, "following does not implicitly attack the leader");

    auto const path = std::vector<lc1::Waypoint>{{.position = npc.position()},
                                                 {.position = npc.position() + glm::vec3{4, 0, 0}}};
    lc1::PatrolAiCharacterController patrol{bindings, path, 0.5F};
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

    lc1::DemoAiCharacterController demo{bindings, std::array{&leader}, path, 0.5F};
    npc.set_controller(&demo);
    check(demo.decide(0.1F).swing_weapon, "demo attacks use explicit targets");
    demo.forget_action_target(leader);
    check(!demo.decide(0.1F).swing_weapon,
          "removing the last demo target does not fall back to attacking the leader");
    lc1::DemoAiCharacterController recruited{bindings, std::array{&leader}, path, 0.5F};
    npc.set_controller(&recruited);
    party.command(leader, npc, lc1::CompanionOrder::Follow);
    check(!recruited.decide(0.1F).swing_weapon && !recruited.patrolling(),
          "a recruited demo NPC follows without attacking its leader");

    bool unimplemented = false;
    try {
        lc1::ScriptedAiCharacterController scripted{bindings};
    }
    catch (lc1::Error const &error) {
        unimplemented =
            std::string_view{error.what()} == "ScriptedAiCharacterController: Unimplemented";
    }
    check(unimplemented, "scripted AI fails explicitly at construction before it can be installed");
    npc.set_controller(nullptr);
}
} // namespace tests
