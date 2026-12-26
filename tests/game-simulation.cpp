#include "lc1/game/session/game-simulation.hpp"
#include "lc1/error.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "support/check.hpp"
#include "support/save-slot.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <thread>

namespace tests {
template <typename Predicate>
std::shared_ptr<lc1::WorldSnapshot const> wait_for(lc1::GameSimulation const &simulation,
                                                   Predicate predicate)
{
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < deadline) {
        auto state = simulation.snapshot();
        if (predicate(*state))
            return state;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    throw std::runtime_error("simulation did not publish the expected state within five seconds");
}

void interpolation_identity()
{
    using namespace lc1;
    WorldSnapshot from{};
    from.arrows = {{{1}, 2, {4, 0, 0}, {1, 0, 0}, 1, 1},
                   {{2}, 2, {6, 0, 0}, {1, 0, 0}, 1, 1},
                   {{1}, 3, {12, 0, 0}, {3, 0, 0}, 1, 1}};
    from.campaign.emplace();
    from.campaign->horses = {{7, 0, 0, 2, 0, 0, 350}, {3, 0, 0, 6, 0, 0, 10}};
    from.trees = {{5, {}, {.cuts = 1, .fall_time = 1}}, {4, {}, {.cuts = 1, .fall_time = 2}}};
    auto to = from;
    std::ranges::reverse(to.arrows);
    to.arrows[0].position.x = 16;
    to.arrows[1].position.x = 8;
    to.arrows[2].sequence = 4;
    to.arrows[2].position.x = 99;
    std::ranges::reverse(to.campaign->horses);
    to.campaign->horses[0].x = 14;
    to.campaign->horses[1].rider = 1;
    to.campaign->horses[1].x = 21;
    std::ranges::reverse(to.trees);
    to.trees.front().instance.fall_time = 4;
    auto mid = interpolate_world(from, to, .5F);
    check(mid.arrows[0].position.x == 14 && mid.arrows[1].position.x == 7 &&
              mid.arrows[2].position.x == 99,
          "match projectiles by shooter and sequence and keep new shots intact");
    check(mid.campaign->horses[0].x == 10 && mid.campaign->horses[1].x == 21 &&
              mid.trees.front().instance.fall_time == 3,
          "horse and tree interpolation follows identity and mount transitions");
}

void presentation_interpolation()
{
    lc1::GameWorld world{lc1::Save{fixtures / "saves/01"}, dialog_catalog, fixtures};
    auto previous = lc1::capture_world(world);
    for (auto &character : previous.characters) {
        character.pose.world_transform.position = {0, 0, 0};
        character.pose.world_transform.rotation.y = 179;
        character.pose.relative_look_yaw = -20;
        character.pose.relative_look_pitch = -10;
    }
    auto current = previous;
    previous.world_hours = 23.75;
    current.world_hours = 24.25;
    current.tick = 2;
    current.players.at(lc1::PlayerId{1}).input_sequence = 7;
    for (auto &character : current.characters) {
        character.pose.world_transform.position = {10, 2, -4};
        character.pose.world_transform.rotation.y = -179;
        character.pose.relative_look_yaw = 20;
        character.pose.relative_look_pitch = 10;
        character.attack_sequence = 3;
    }
    // Multiple render frames between the same ticks must keep advancing smoothly.
    for (float alpha : {0.0F, 0.25F, 0.5F, 0.75F, 1.0F}) {
        auto const rendered = lc1::interpolate_world(previous, current, alpha);
        check(rendered.time_of_day() == std::fmod(23.75 + alpha * .5, 24.),
              "interpolated clock crosses midnight");
        check(rendered.tick == 2 && rendered.players.at(lc1::PlayerId{1}).input_sequence == 7,
              "presentation preserves latest simulation acknowledgements");
        for (auto const &character : rendered.characters) {
            auto const &pose = character.pose;
            check(glm::distance(pose.position(), glm::vec3{10, 2, -4} * alpha) < 0.0001F,
                  "all characters interpolate translation at render cadence");
            check(std::abs(pose.body_yaw() - (179 + 2 * alpha)) < 0.0001F,
                  "body yaw crosses the seam along the shortest arc");
            check(std::abs(pose.look_yaw() - (-20 + 40 * alpha)) < 0.0001F &&
                      std::abs(pose.look_pitch() - (-10 + 20 * alpha)) < 0.0001F,
                  "camera look angles use the same interpolation fraction");
            check(character.attack_sequence == 3,
                  "discrete attack events use the latest tick without interpolation");
        }
    }
    check(previous.player(lc1::PlayerId{1}).pose.position() == glm::vec3{} &&
              current.player(lc1::PlayerId{1}).pose.position() == glm::vec3{10, 2, -4},
          "render interpolation does not change authoritative snapshots");

    auto &previous_attacker = previous.characters.front();
    auto &current_attacker = current.characters.front();
    previous_attacker.attack_sequence = current_attacker.attack_sequence;
    previous_attacker.attack_progress = .25F;
    current_attacker.attack_progress = .75F;
    previous_attacker.attack_phase = 0;
    current_attacker.attack_phase = 1;
    previous_attacker.timed_animation =
        lc1::TimedCharacterAnimation{lc1::CharacterAnimation::Attack, .5F, 2.F};
    current_attacker.timed_animation =
        lc1::TimedCharacterAnimation{lc1::CharacterAnimation::Attack, 1.5F, 2.F};
    auto const mid = lc1::interpolate_world(previous, current, .5F).characters.front();
    check(mid.attack_phase == .5F && mid.attack_progress == .5F &&
              mid.timed_animation->sample_time(3.F) == 1.5F,
          "body, weapon and procedural blade share one interpolated swing");
    auto removed = current.characters.front();
    current.characters.erase(current.characters.begin());
    auto added = removed;
    added.keyid = previous.characters.back().keyid + 1;
    added.pose.world_transform.position = {100, 0, 0};
    current.characters.push_back(added);
    auto const changed = lc1::interpolate_world(previous, current, 0.5F);
    check(changed.characters.size() == current.characters.size() &&
              changed.characters.front().keyid != removed.keyid &&
              changed.characters.back().keyid == added.keyid &&
              changed.characters.back().pose.position() == added.pose.position(),
          "presentation uses current roster and does not interpolate entrants");
    for (auto const &character :
         changed.characters | std::views::take(changed.characters.size() - 1))
        check(character.pose.position() == glm::vec3{5, 1, -2},
              "surviving characters still interpolate after the roster shifts");
}

void showcase_collision()
{
    lc1::Save const save{fixtures / "saves/01"};
    auto const platform = lc1::demo::showcase_blocks(save.continent()).front();
    lc1::GameSimulation simulation{save, dialog_catalog, fixtures};
    auto const &continent = simulation.continent();
    auto const feet = continent.spawn() + (platform.min + platform.max) * 0.5F;
    check(lc1::WorldCollision{continent}.can_stand(feet, 0.3F, 1.8F),
          "the game world has no invisible showcase platform");
    auto const exhibit = lc1::demo::make_continent(save.continent(), fixtures);
    check(!lc1::WorldCollision{exhibit}.can_stand(feet, 0.3F, 1.8F),
          "the standalone exhibit keeps platform collision");
}

void configured_gravity()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    lc1::SimulationSettings settings;
    settings.physics.gravity = 2.F;
    lc1::GameWorld world{lc1::Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto &player = world.player(lc1::PlayerId{1});
    auto const y = player.position().y;
    player.request_jump();
    world.update(.125F, {});
    check(std::abs(player.position().y - y -
                   (std::sqrt(4.F * player.jump_height()) * .125F - .015625F)) < .0001F,
          "world applies configured gravity while retaining the saved jump height");
}

void fixed_rate_and_messages()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    lc1::Save save{slot.directory()};
    lc1::SimulationSettings settings;
    settings.world.tick_rate = 48;
    settings.world.initial_hour = 23.5;
    settings.world.seconds_per_hour = .25;
    lc1::GameSimulation simulation{save, dialog_catalog, fixtures, settings};
    auto connection = simulation.connect(lc1::PlayerId{1});
    auto const initial = simulation.snapshot();
    auto const initial_position = initial->player(lc1::PlayerId{1}).pose.position();
    lc1::PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement = {0, 1};
    simulation.set_time_rate(0.01F);
    check(connection.presentation_snapshot().time_rate == 0.01F,
          "presentation follows rate changes between ticks");
    simulation.set_time_rate(4.F);
    auto const started = connection.submit(input);
    // No render update or further input is needed for simulation progress.
    auto const moving =
        wait_for(simulation, [&](auto const &state) { return state.tick >= started.tick + 8; });
    check(moving->players.at(lc1::PlayerId{1}).input_sequence == started.sequence &&
              moving->players.at(lc1::PlayerId{1}).input_tick == started.tick,
          "published state acknowledges the input sequence and its simulation tick");
    lc1::GameWorld reference{save, dialog_catalog, fixtures};
    lc1::PlayerControls controls;
    lc1::PlayerCharacterController player_controller{controls};
    reference.player(lc1::PlayerId{1}).set_controller(&player_controller);
    for (std::uint64_t tick = 1; tick <= moving->tick; ++tick) {
        if (tick == started.tick)
            controls = input;
        reference.update(1.F / settings.world.tick_rate, {});
    }
    check(glm::distance(reference.player(lc1::PlayerId{1}).position(),
                        moving->player(lc1::PlayerId{1}).pose.position()) < 0.0001F,
          "worker state equals the same number of fixed simulation steps without rendering");
    check(initial->player(lc1::PlayerId{1}).pose.position() == initial_position,
          "previously acquired snapshots remain immutable while the worker advances");

    check(moving->time_of_day() == std::fmod(23.5 + moving->simulation_seconds / .25, 24.) &&
              moving->time_rate == 4,
          "the headless simulation owns the clock and publishes its rate");
    check(moving->simulation_seconds ==
              static_cast<double>(moving->tick) / settings.world.tick_rate,
          "accelerated time and physics use the same completed ticks");
    simulation.set_time_rate(1.F);
    // A tick still being computed cannot have contributed to presentation yet.
    auto before_publish = std::chrono::steady_clock::now();
    auto const baseline = simulation.snapshot()->tick;
    wait_for(simulation, [&](auto const &) {
        auto const before_read = std::chrono::steady_clock::now();
        auto const state = simulation.snapshot();
        if (state->tick == baseline) {
            before_publish = before_read;
            return false;
        }
        auto const frame = connection.presentation_snapshot();
        std::chrono::duration<double> const elapsed =
            std::chrono::steady_clock::now() - before_publish;
        check(frame.simulation_seconds <=
                  double(frame.tick - 1) / settings.world.tick_rate + elapsed.count() + 1e-6,
              "interpolation starts when the completed tick becomes available");
        return true;
    });
    // Exercise the clock-to-alpha conversion, not just interpolate_world with a supplied alpha.
    wait_for(simulation, [&](auto const &) {
        auto const frame = connection.presentation_snapshot();
        auto const ticks = frame.simulation_seconds * settings.world.tick_rate;
        return ticks > frame.tick - 0.9 && ticks < frame.tick - 0.1;
    });
    auto const stopped = connection.submit({});
    auto const released = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence >= stopped.sequence;
    });
    auto const later =
        wait_for(simulation, [&](auto const &state) { return state.tick >= released->tick + 5; });
    check(later->player(lc1::PlayerId{1}).pose.position() ==
              released->player(lc1::PlayerId{1}).pose.position(),
          "released held movement stays stopped across later ticks");
    auto saved = simulation.save_data();
    check(saved.wait_for(std::chrono::seconds{5}) == std::future_status::ready,
          "save request completes on the worker");
    auto const data = saved.get();
    auto const player = std::ranges::find(data.characters, data.session.players.front().character,
                                          &lc1::SerializedCharacter::keyid);
    check(player != data.characters.end() && glm::vec3{player->x, player->y, player->z} ==
                                                 later->player(lc1::PlayerId{1}).pose.position(),
          "save contains a coherent worker-owned world state");
}

void construction_messages()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &actor = *std::ranges::find(data.characters, data.session.players.front().character,
                                     &SerializedCharacter::keyid);
    actor.bag = {{game::wood.keyid, 3}};
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.construction.chest = {1, .15F};
    GameSimulation simulation{Save{slot.directory()}, dialog_catalog, fixtures, settings};
    PlayerId const player{1};
    auto connection = simulation.connect(player);
    auto send = [&](BuildInput build) {
        PlayerControls controls{};
        controls.build = build;
        return connection.submit(controls);
    };
    send({.action = BuildAction::Place, .point = {1.55F, 0, 64}});
    send({});
    auto plan = wait_for(simulation, [](auto const &s) { return !s.sites.empty(); });
    auto id = plan->sites.front().id;
    send({.action = BuildAction::Deliver, .site = id, .hammer = true});
    wait_for(simulation, [](auto const &s) { return s.sites.front().complete(); });
    auto const deposit =
        send({.action = BuildAction::Deliver, .site = id, .item = game::wood.keyid});
    auto state = wait_for(simulation, [&](auto const &s) { return s.tick > deposit.tick + 3; });
    check(state->sites.size() == 1 &&
              state->sites.front().contents == std::vector<unsigned>{game::wood.keyid} &&
              state->player(player).bag.quantity_of(game::wood.keyid) == 1,
          "the simulation holds hammering across ticks but consumes each placement and transfer "
          "once");
}

void one_shot_inputs()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    lc1::GameSimulation simulation{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
    auto connection = simulation.connect(lc1::PlayerId{1});
    lc1::PlayerControls input;
    input.view.keyboard_enabled = true;
    input.view.mouse_enabled = true;
    input.view.mode = lc1::ViewMode::FirstPerson;
    input.view.look_delta = {20, -10};
    input.jump = true;
    input.swing_weapon = true;
    auto const pressed = connection.submit(input);
    auto const applied = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence == pressed.sequence;
    });
    check(applied->player(lc1::PlayerId{1}).attack_sequence == 1 &&
              std::abs(applied->player(lc1::PlayerId{1}).pose.position().y) < 0.001F,
          "an attack takes priority over a simultaneous jump at the tick boundary");
    check(std::abs(applied->player(lc1::PlayerId{1}).pose.body_yaw() + 1) < 0.001F,
          "mouse displacement is applied once, independently of the tick rate");
    auto const landed =
        wait_for(simulation, [&](auto const &state) { return state.tick >= applied->tick + 130; });
    check(landed->player(lc1::PlayerId{1}).attack_sequence == 1 &&
              std::abs(landed->player(lc1::PlayerId{1}).pose.position().y) < 0.001F &&
              landed->player(lc1::PlayerId{1}).pose.body_yaw() ==
                  applied->player(lc1::PlayerId{1}).pose.body_yaw(),
          "jump, attack and mouse deltas do not repeat while the last input is held");

    lc1::PlayerControls jump;
    jump.view.keyboard_enabled = true;
    jump.jump = true;
    auto const jump_stamp = connection.submit(jump);
    auto const jumping = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence == jump_stamp.sequence;
    });
    check(jumping->player(lc1::PlayerId{1}).pose.position().y > 0,
          "jumping is accepted again after attack recovery");

    // A burst of render frames can release a key before the worker consumes its press.
    input.view.look_delta = {};
    input.jump = false;
    input.swing_weapon = true;
    connection.submit(input);
    auto const release = connection.submit({});
    auto const after = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence >= release.sequence;
    });
    check(after->player(lc1::PlayerId{1}).attack_sequence == 2,
          "a press survives a release frame before the next simulation tick");
}

void independent_players()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    auto data = lc1::Save{slot.directory()}.data();
    data.session.players = {{17, 1}, {29, 100024}};
    lc1::Save::write(slot.directory(), data);
    lc1::GameSimulation simulation{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
    auto first = simulation.connect(lc1::PlayerId{17});
    auto second = simulation.connect(lc1::PlayerId{29});
    bool rejected = false;
    try {
        simulation.connect(lc1::PlayerId{1}); // Character 1 is not player 1.
    }
    catch (lc1::Error const &) {
        rejected = true;
    }
    check(rejected, "binding requires a player identity, never a character id");
    auto const initial = simulation.snapshot();
    lc1::PlayerControls forward;
    forward.view.keyboard_enabled = true;
    forward.movement = {0, 1};
    forward.nod = true;
    lc1::PlayerControls right = forward;
    right.movement = {1, 0};
    auto const a = first.submit(forward);
    auto const b = second.submit(right);
    check(a.sequence == 1 && b.sequence == 1, "each player has an independent input sequence");
    auto const moving = wait_for(
        simulation, [&](auto const &state) { return state.tick >= std::max(a.tick, b.tick) + 5; });
    auto const first_start = initial->player(first.player_id()).pose.position();
    auto const second_start = initial->player(second.player_id()).pose.position();
    auto const first_pose = moving->player(first.player_id()).pose.position();
    auto const second_pose = moving->player(second.player_id()).pose.position();
    check(first_pose.z < first_start.z && first_pose.x == first_start.x &&
              second_pose.x > second_start.x && second_pose.z == second_start.z,
          "two bound players move their own characters along independent axes");
    check(moving->player(first.player_id()).nod_sequence == 1 &&
              moving->player(second.player_id()).nod_sequence == 1,
          "one-shot actions are published for every player and consumed once");
    auto const stop = first.submit({});
    auto const released = wait_for(simulation, [&](auto const &state) {
        return state.players.at(first.player_id()).input_sequence == stop.sequence;
    });
    auto const later =
        wait_for(simulation, [&](auto const &state) { return state.tick >= released->tick + 4; });
    check(later->player(first.player_id()).pose.position() ==
                  released->player(first.player_id()).pose.position() &&
              later->player(second.player_id()).pose.position().x >
                  released->player(second.player_id()).pose.position().x &&
              later->players.at(second.player_id()).input_sequence == b.sequence,
          "releasing one connection preserves the other player's held input and acknowledgement");
    second.submit({});
    auto const saved = simulation.save_data().get();
    check(saved.session.players.size() == 2, "host checkpoint includes both players");
}

void client_views()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.players = {{17, 1}, {29, 2}};
    Save::write(slot.directory(), data);
    GameSimulation simulation{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const first = simulation.connect(PlayerId{17});
    auto const second = simulation.connect(PlayerId{29});
    GameClient const &leader = first;
    GameClient const &member = second;
    auto const talk =
        leader.send({.controls = {.view = {.keyboard_enabled = true}, .interact = true}});
    auto const nod = member.send({.controls = {.nod = true}});
    auto const host = wait_for(simulation, [&](WorldSnapshot const &state) {
        return state.players.at(leader.player_id()).input_sequence == talk &&
               state.players.at(member.player_id()).input_sequence == nod;
    });
    auto const a = leader.presentation_snapshot();
    auto const b = member.presentation_snapshot();
    auto const &own = a.players.at(leader.player_id());
    auto const &other = b.players.at(leader.player_id());
    check(own.dialog && !own.dialog->responses.empty() && own.interaction_target &&
              own.input_sequence == talk &&
              own.input_tick == host->players.at(leader.player_id()).input_tick,
          "the respondent gets its choices, interaction target and input receipt");
    check(!other.dialog && !other.interaction_target && !other.input_sequence &&
              !other.input_tick && !a.players.at(member.player_id()).input_sequence &&
              b.players.at(member.player_id()).input_sequence == nod,
          "neither client receives the other player's choices or input receipt");
    check(b.character(own.dialog->speaker).speech &&
              a.player(member.player_id()).nod_sequence == 1 &&
              !a.can_manage_equipment(leader.player_id(), a.player(member.player_id())),
          "public speech, gestures and human control remain visible to both clients");
    check(host->players.at(leader.player_id()).dialog &&
              host->players.at(member.player_id()).input_sequence == nod,
          "client views leave the host snapshot intact");
}

void control_transfer_requests_are_consumed_once()
{
    TestSaveSlot checkpoint{lc1::game::sword.keyid};
    lc1::GameSimulation simulation{lc1::Save{checkpoint.directory()}, dialog_catalog, fixtures};
    auto connection = simulation.connect(lc1::PlayerId{1});
    auto const original = simulation.snapshot()->players.at(lc1::PlayerId{1}).character_id;
    auto const second = lc1::CharacterId{2};
    auto const third = lc1::CharacterId{100024};
    connection.transfer_control(second);
    auto const first_change = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).character_id == second;
    });
    connection.transfer_control(third);
    auto const next_change = wait_for(simulation, [&](auto const &state) {
        return state.tick > first_change->tick &&
               state.players.at(lc1::PlayerId{1}).character_id == third;
    });
    auto const following_tick = wait_for(
        simulation, [&](auto const &state) { return state.tick >= next_change->tick + 1; });
    check(following_tick->players.at(lc1::PlayerId{1}).character_id == third,
          "a consumed transfer request does not return on the next tick");
    auto const settled = wait_for(
        simulation, [&](auto const &state) { return state.tick >= next_change->tick + 6; });
    check(settled->players.at(lc1::PlayerId{1}).character_id == third &&
              settled->players.at(lc1::PlayerId{1}).character_id != original,
          "successive control transfers do not replay an earlier request");
    check(connection.presentation_snapshot().player(connection.player_id()).keyid == third.value,
          "the bound client follows the new character without reconnecting");
    connection.submit({.crouch = true});
    auto const crouched = wait_for(simulation, [&](auto const &state) {
        return state.player(lc1::PlayerId{1}).crouch_amount == 1;
    });
    check(crouched->player(lc1::PlayerId{1}).keyid == third.value &&
              crouched->character(second).crouch_amount == 0,
          "held crouch follows the current player binding after control transfer");
    connection.submit({});
    wait_for(simulation,
             [&](auto const &state) { return state.player(lc1::PlayerId{1}).crouch_amount == 0; });
}

void equipment_and_tool_messages()
{
    using namespace lc1;
    TestSaveSlot slot{lc1::game::sword.keyid};
    auto data = Save{slot.directory()}.data();
    auto const id = data.session.players.front().character;
    for (auto &character : data.characters)
        if (character.keyid == id) {
            character.main_hand = 0;
            character.equipment.erase(EquipmentType::Head);
        }
    for (auto &state : data.characters)
        if (state.keyid == id)
            state.bag = {
                {game::flashlight.keyid, 1}, {game::iron_helmet.keyid, 1}, {game::wood.keyid, 3}};
    Save::write(slot.directory(), data);
    GameSimulation simulation{Save{slot.directory()}, dialog_catalog, fixtures};
    auto connection = simulation.connect(PlayerId{1});
    auto const before = simulation.snapshot();
    connection.send(
        {.equipment = EquipmentRequest{CharacterId{id}, game::iron_helmet.keyid, true}});
    connection.send({.equipment = EquipmentRequest{CharacterId{id}, game::flashlight.keyid, true}});
    auto const released = connection.submit({});
    auto const equipped = wait_for(simulation, [&](auto const &state) {
        return state.players.at(PlayerId{1}).input_sequence >= released.sequence;
    });
    check(equipped->player(PlayerId{1}).equipment.contains(EquipmentType::Head),
          "equipping the flashlight must preserve the preceding helmet request");
    check(equipped->player(PlayerId{1}).main_hand == game::flashlight.keyid,
          "equipment request survives a release frame before its simulation tick");
    auto const frame = interpolate_world(*before, *equipped, 0);
    auto const &shown = frame.player(PlayerId{1});
    check(shown.main_hand == game::flashlight.keyid &&
              shown.equipment.at(EquipmentType::Head) == game::iron_helmet.keyid &&
              shown.bag.quantity_of(game::flashlight.keyid) == 0 &&
              before->player(PlayerId{1}).bag.quantity_of(game::flashlight.keyid) == 1,
          "the first interpolated frame uses the new slots and inventory from the same tick");
    connection.submit({.swing_weapon = true});
    auto const clicked = connection.submit({});
    auto const lit = wait_for(simulation, [&](auto const &state) {
        return state.players.at(PlayerId{1}).input_sequence >= clicked.sequence;
    });
    auto const later =
        wait_for(simulation, [&](auto const &state) { return state.tick >= lit->tick + 2; });
    check(lit->player(PlayerId{1}).flashlight_on && later->player(PlayerId{1}).flashlight_on,
          "left-click tool use survives release and is consumed once");
    connection.send({.drop = DropRequest{CharacterId{id}, {game::wood.keyid, 1}}});
    connection.send({.drop = DropRequest{CharacterId{id}, {game::wood.keyid, 1}}});
    auto const after_drop = connection.submit({});
    auto const dropped = wait_for(simulation, [&](auto const &state) {
        return state.players.at(PlayerId{1}).input_sequence >= after_drop.sequence &&
               state.tick >= after_drop.tick + 2;
    });
    check(dropped->dropped_items.size() == 2 &&
              dropped->player(PlayerId{1}).bag.quantity_of(game::wood.keyid) == 1,
          "queued discards survive an empty input frame and each applies once");

    auto const save_data = simulation.save_data().get();
    auto const saved_player =
        std::ranges::find(save_data.characters, id, &SerializedCharacter::keyid);
    check(saved_player != save_data.characters.end() && saved_player->flashlight_on.value(),
          "worker save includes flashlight switch state");
}

void prepared_attack_input()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    lc1::GameSimulation simulation{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
    auto connection = simulation.connect(lc1::PlayerId{1});
    lc1::PlayerControls input;
    input.view.mouse_enabled = true;
    input.view.look_delta = {-20, 0};
    input.swing_weapon = true;
    input.hold_attack = true;
    auto const pressed = connection.submit(input);
    auto const prepared = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence >= pressed.sequence &&
               state.tick >= pressed.tick + 20;
    });
    auto const &actor = prepared->player(lc1::PlayerId{1});
    check(actor.preparing_attack && actor.attack_direction == lc1::AttackDirection::Left &&
              actor.attack_phase == 0,
          "simulation holds the selected attack at the end of windup across ticks");
    input.view.look_delta = {};
    input.swing_weapon = false;
    input.hold_attack = false;
    input.release_attack = true;
    connection.submit(input);
    input.release_attack = false;
    auto const released = connection.submit(input);
    auto const completed = wait_for(simulation, [&](auto const &state) {
        return state.players.at(lc1::PlayerId{1}).input_sequence >= released.sequence &&
               state.tick >= released.tick + 65;
    });
    auto const &after = completed->player(lc1::PlayerId{1});
    check(!after.preparing_attack && after.attack_progress == 1 &&
              after.attack_sequence == actor.attack_sequence,
          "release survives subsequent frames and completes the prepared attack once");
}

void failure_and_shutdown()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    {
        lc1::GameSimulation simulation{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
        auto connection = simulation.connect(lc1::PlayerId{1});
        lc1::PlayerControls invalid;
        invalid.view.keyboard_enabled = true;
        invalid.movement.x = std::numeric_limits<float>::quiet_NaN();
        connection.submit(invalid);
        auto save_request = simulation.save_data();
        check(save_request.wait_for(std::chrono::seconds{5}) == std::future_status::ready,
              "worker failure releases a waiting save caller");
        bool rejected = false;
        try {
            save_request.get();
        }
        catch (lc1::Error const &) {
            rejected = true;
        }
        check(rejected, "simulation exceptions propagate through save requests");
        rejected = false;
        try {
            simulation.snapshot();
        }
        catch (lc1::Error const &) {
            rejected = true;
        }
        check(rejected, "simulation exceptions propagate when the main thread polls state");
        rejected = false;
        try {
            connection.presentation_snapshot();
        }
        catch (lc1::Error const &) {
            rejected = true;
        }
        check(rejected, "the client reports a failed simulation instead of presenting stale state");
    }
    // Exercise cancellation both while sleeping and immediately after construction.
    for (int i = 0; i < 5; ++i) {
        lc1::GameSimulation simulation{lc1::Save{slot.directory()}, dialog_catalog, fixtures};
    }
}
} // namespace tests
