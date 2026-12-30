#include "lc1/error.hpp"
#include "lc1/game/debug/world-setup.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/session/game-server.hpp"
#include "lc1/game/session/player-prediction.hpp"
#include "support/check.hpp"
#include "support/client.hpp"
#include "support/save-slot.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <future>
#include <iostream>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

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

void embedded_arrow_pose()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    GameWorld world{Save{fixtures / "saves/01"}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    auto server = capture_world(world);
    auto &actor = server.local_player(id);
    auto const origin = actor.pose.position();
    actor.pose.world_transform.rotation.y = 0;
    auto previous = server;
    auto &prior = previous.local_player(id).pose;
    prior.world_transform.position.x -= 2;
    prior.world_transform.rotation.y = -180;
    prior.body.height *= .8F;
    // The arrow appears for the first time in the newer tick.
    server.dropped_items = {
        {game::arrow.keyid,
         {origin.x + .2F, origin.y + actor.pose.body.height * .5F, origin.z},
         {},
         std::optional{ArrowImpact{1, actor.keyid, {.2F, .5F, 0}, {0, 0, -1}, 0}}}};
    auto frame = interpolate_world(previous, server, .5F);
    auto const &item = frame.dropped_items.front();
    auto const remote = frame.placed_arrow(item);
    auto const &direction = remote.impact.value()->direction;
    check(glm::distance(remote.point(),
                        origin + glm::vec3{-1, actor.pose.body.height * .45F, .2F}) < .0001F &&
              std::abs(direction[0] - 1) < .0001F,
          "a new hit follows the interpolated position, yaw and crouch");

    PlayerPrediction prediction;
    PlayerControls controls;
    controls.view.mode = ViewMode::ThirdPerson;
    controls.view.keyboard_enabled = controls.view.mouse_enabled = true;
    controls.movement = {1, 0};
    auto const now = PlayerPrediction::Clock::time_point{};
    prediction.submit(1, controls, now);
    prediction.apply(world.continent(), id, server, frame, 10, now, now + 100ms);
    auto &pose = frame.local_player(id).pose;
    controls.view.look_delta.x = -90 / PlayerCharacterController::look_sensitivity;
    controls.view.preview(pose, controls.movement);
    auto const local = frame.placed_arrow(item);
    check(pose.position().x > origin.x &&
              glm::distance(local.point(), pose.position() + glm::vec3{0, pose.body.height * .5F,
                                                                       -.2F}) < .0001F &&
              std::abs(local.impact.value()->direction[0] + 1) < .0001F,
          "an embedded arrow follows unacknowledged movement and this frame's turn");
    check(item.position == server.dropped_items.front().position && item.impact.value()->yaw == 0,
          "drawing an impact leaves the received coordinates untouched");

    frame.campaign.emplace().horses = {{7, 0, actor.keyid, 20, 0, 30, 0}};
    auto mounted = item;
    mounted.impact.value()->attached = 0;
    mounted.impact.value()->horse = 7;
    check(glm::distance(frame.placed_arrow(mounted).point(),
                        pose.position() + glm::vec3{0, Horse::body.height * .5F, -.2F}) < .0001F,
          "a ridden horse follows its rider while retaining its own hit height");
    frame.campaign->horses.front().rider = 0;
    check(glm::distance(frame.placed_arrow(mounted).point(),
                        glm::vec3{20.2F, Horse::body.height * .5F, 30}) < .0001F,
          "an unmounted horse uses its own pose");
    frame.characters.clear();
    check(frame.placed_arrow(item).position == item.position,
          "an impact outside the detailed roster keeps the server position");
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
        character.moving = true;
        character.horizontal_velocity = {-2, 1};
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
            check(character.moving && character.horizontal_velocity == glm::vec2{-2, 1},
                  "starting to move uses the new velocity even while position interpolates");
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
    previous_attacker.moving = true;
    previous_attacker.pose.world_transform.rotation.y = 0;
    current_attacker.pose.world_transform.rotation.y = 60;
    previous_attacker.horizontal_velocity = {0, -1};
    current_attacker.horizontal_velocity = {-std::sqrt(3.F), -1};
    auto const turning = lc1::interpolate_world(previous, current, .5F).characters.front();
    auto const local = glm::transpose(glm::mat3{turning.pose.transform().rigid_matrix()}) *
                       glm::vec3{turning.horizontal_velocity.x, 0, turning.horizontal_velocity.y};
    check(glm::distance(local, glm::vec3{0, 0, -1.5F}) < .0001F,
          "a forward stride stays aligned with a turning body while its speed interpolates");

    current_attacker.horizontal_velocity = {0, .25F};
    auto const reversing = lc1::interpolate_world(previous, current, .5F).characters.front();
    check(glm::distance(reversing.horizontal_velocity, glm::vec2{0, .625F}) < .0001F,
          "a reversal changes step direction without snapping the speed or inventing a side step");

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
    lc1::GameServer server{save.directory(), dialog_catalog, fixtures, settings};
    auto &simulation = server.simulation();
    lc1::GameClient client{server.endpoint(), fixtures, dialog_catalog};
    select_character(client, {1});
    auto connection = simulation.connect(client.player_id());
    auto const initial = simulation.snapshot();
    auto const initial_position = initial->player(lc1::PlayerId{1}).pose.position();
    lc1::PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement = {0, 1};
    simulation.set_time_rate(0.01F);
    wait_frame(client, [](auto const &frame) { return frame.time_rate == 0.01F; });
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
    auto const baseline = client.presentation_snapshot().tick;
    wait_for(simulation, [&](auto const &) {
        auto const before_read = std::chrono::steady_clock::now();
        auto const frame = client.presentation_snapshot();
        if (frame.tick == baseline) {
            before_publish = before_read;
            return false;
        }
        std::chrono::duration<double> const elapsed =
            std::chrono::steady_clock::now() - before_publish;
        check(frame.simulation_seconds <=
                  double(frame.tick - 1) / settings.world.tick_rate + elapsed.count() + 1e-6,
              "interpolation starts when the completed tick becomes available");
        return true;
    });
    // Exercise the clock-to-alpha conversion, not just interpolate_world with a supplied alpha.
    wait_for(simulation, [&](auto const &) {
        auto const frame = client.presentation_snapshot();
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
    auto const player =
        std::ranges::find(data.characters, later->players.at(client.player_id()).character_id.value,
                          &lc1::SerializedCharacter::keyid);
    check(player != data.characters.end() && glm::vec3{player->x, player->y, player->z} ==
                                                 later->player(lc1::PlayerId{1}).pose.position(),
          "save contains a coherent worker-owned world state");
}

void predicted_controls()
{
    using namespace lc1;
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.world.tick_rate = 10;
    GameServer server{slot.directory(), dialog_catalog, fixtures, settings};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto id = client.player_id();
    select_character(client, {1});
    auto &host = server.simulation();
    host.set_time_rate(.01F);
    auto initial = wait_frame(client, [](auto const &s) { return s.time_rate == .01F; });
    auto const start = initial.player(id).pose;
    PlayerControls input;
    input.view.mode = ViewMode::ThirdPerson;
    input.view.keyboard_enabled = input.view.mouse_enabled = true;
    input.view.look_delta = {-120, -40};
    input.movement.y = 1;
    input.jump = true;
    auto expected = start;
    input.view.preview(expected, input.movement);
    auto seq = client.send({input});
    auto moved = wait_frame(client, [&](auto const &s) {
        auto const p = s.player(id).pose.position();
        return p.y > start.position().y && p.z < start.position().z;
    });
    check(moved.players.at(id).input_sequence < seq &&
              moved.player(id).pose.body_yaw() != start.body_yaw() &&
              moved.player(id).pose.look_direction() == expected.look_direction() &&
              host.snapshot()->player(id).pose.position() == start.position(),
          "turning, jumping and forward movement are visible before the authoritative tick");
    host.set_time_rate(1);
    auto ack =
        wait_frame(client, [&](auto const &s) { return s.players.at(id).input_sequence == seq; });
    check(ack.player(id).pose.look_direction() == expected.look_direction() &&
              host.snapshot()->player(id).pose.look_direction() == expected.look_direction(),
          "accepting an input neither doubles the previewed turn nor undoes it");
}

void predicted_motion()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    TestSaveSlot slot;
    SimulationSettings settings;
    settings.physics.gravity = 4;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    PlayerId const id{1};
    auto server = capture_world(world);
    auto const start = server.player(id).pose.position();
    auto const time = PlayerPrediction::Clock::time_point{};
    PlayerControls controls;
    controls.view.keyboard_enabled = true;
    controls.movement = {1, 1};
    controls.gait = Gait::Sprint;
    controls.jump = true;
    PlayerPrediction prediction;
    prediction.submit(1, controls, time);
    auto const original = controls;
    controls.jump = false;
    for (int i = 1; i < 10; ++i)
        prediction.submit(i + 1, controls, time + i * 10ms);
    auto frame = server;
    prediction.apply(world.continent(), id, server, frame, 10, time, time + 100ms);
    world.update(.1F, {{id, original}});
    auto const position = frame.player(id).pose.position();
    check(position.y > start.y && position.x > start.x && position.z < start.z &&
              frame.player(id).running && frame.player(id).moving &&
              glm::distance(position, world.player(id).position()) < .0001F &&
              server.player(id).pose.position() == start,
          "ten render inputs predict one sprint step with the server's gravity, not ten steps");

    auto airborne = capture_world(world);
    auto const displacement = world.player(id).position() - start;
    auto const velocity = glm::vec2{displacement.x, displacement.z} / .1F;
    check(glm::distance(frame.player(id).horizontal_velocity, velocity) < .001F &&
              glm::distance(airborne.player(id).horizontal_velocity, velocity) < .001F &&
              std::abs(glm::length(velocity) - world.player(id).horizontal_speed()) < .001F,
          "prediction and server snapshots preserve both horizontal components during a jump");
    airborne.tick = 1;
    airborne.players.at(id).input_sequence = 10;
    prediction.apply(world.continent(), id, airborne, frame, 10, time + 100ms, time + 100ms);
    prediction.apply(world.continent(), id, airborne, frame, 10, time + 100ms, time + 200ms);
    world.update(.1F, {});
    check(glm::distance(frame.player(id).pose.position(), world.player(id).position()) < .0001F,
          "the acknowledged jump resumes with its vertical velocity and sprint remains held");

    auto acknowledged = capture_world(world);
    acknowledged.tick = 2;
    acknowledged.players.at(id).input_sequence = 10;
    PlayerControls retreat{.view = {.look_delta = {1800, 0},
                                    .keyboard_enabled = true,
                                    .mouse_enabled = true,
                                    .mode = ViewMode::ThirdPerson},
                           .movement = {-1, -1},
                           .gait = Gait::Sprint};
    prediction.submit(11, retreat, time + 200ms);
    prediction.apply(world.continent(), id, acknowledged, frame, 10, time + 200ms, time + 300ms);
    world.update(.1F, {{id, retreat}});
    auto const &actor = world.player(id);
    auto const &local = frame.player(id);
    check(actor.horizontal_speed() > 0 && actor.horizontal_speed() < actor.run_speed() &&
              glm::distance(local.pose.position(), actor.position()) < .0001F &&
              glm::distance(local.horizontal_velocity,
                            glm::vec2{actor.velocity().x, actor.velocity().z}) < .001F &&
              local.pose.body_yaw() == actor.body_yaw(),
          "unacknowledged turning and diagonal retreat replay at the server's reduced speed");

    PlayerPrediction blocked;
    auto &other = *std::ranges::find(server.characters, 100025u, &CharacterSnapshot::keyid);
    other.pose.world_transform.position =
        start -
        glm::vec3{0, 0, server.player(id).pose.body.half_width + other.pose.body.half_width + .1F};
    controls.movement.x = 0;
    blocked.submit(1, controls, time);
    frame = server;
    blocked.apply(world.continent(), id, server, frame, 10, time, time + 200ms);
    auto const distance = start.z - frame.player(id).pose.position().z;
    check(distance > 0 && distance < .101F &&
              glm::distance(frame.player(id).horizontal_velocity, glm::vec2{0, -distance / .2F}) <
                  .001F &&
              frame.character({100025}).pose.position() == other.pose.position(),
          "predicted velocity follows collision-limited travel without moving the obstacle");
}

void set_turning_profile(TestSaveSlot const &slot)
{
    auto data = lc1::Save{slot.directory()}.data();
    auto &player = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &lc1::SerializedCharacter::keyid);
    player.movement_profile = "turning";
    lc1::Save::write(slot.directory(), data);
}

void prediction_animation_motion()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    TestSaveSlot slot;
    set_turning_profile(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    world.player(id).set_body_yaw(180);
    PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement.x = 1;
    input.gait = Gait::Walk;
    PlayerPrediction prediction;
    auto state = capture_world(world);
    auto const start = state.player(id).pose.position();
    auto received = PlayerPrediction::Clock::time_point{};
    // Eight render frames per server tick. Release partway through the first walk cycle.
    for (unsigned tick = 1; tick <= 17; ++tick) {
        if (tick == 11)
            input.movement = {};
        auto frame = state;
        auto now = received;
        for (unsigned i = 0; i < 8; ++i) {
            prediction.submit((tick - 1) * 8 + i + 1, input, now);
            now += 15625us;
            prediction.apply(world.continent(), id, state, frame, 8, received, now);
        }
        world.update(.125F, {{id, input}});
        auto next = capture_world(world);
        next.tick = tick;
        next.players.at(id).input_sequence = tick * 8;
        auto const &expected = next.player(id);
        auto const &preview = frame.player(id);
        check(glm::distance(preview.pose.position(), expected.pose.position()) < .0001F &&
                  std::abs(preview.pose.body_yaw() - expected.pose.body_yaw()) < .001F,
              std::format("tick {} before ack: predicted x={}, yaw={} vs server x={}, yaw={}", tick,
                          preview.pose.position().x, preview.pose.body_yaw(),
                          expected.pose.position().x, expected.pose.body_yaw()));
        check(preview.timed_animation && expected.timed_animation &&
                  preview.timed_animation->clip == expected.timed_animation->clip &&
                  std::abs(preview.timed_animation->seconds - expected.timed_animation->seconds) <
                      .0001F,
              "predicted motion and the sampled clip follow the same clock");
        auto acknowledged = interpolate_world(state, next, 0);
        prediction.apply(world.continent(), id, next, acknowledged, 8, now, now);
        auto const &after = acknowledged.player(id);
        check(after.pose.body_yaw() == preview.pose.body_yaw() && after.timed_animation &&
                  after.timed_animation->clip == preview.timed_animation->clip &&
                  after.timed_animation->seconds == preview.timed_animation->seconds,
              "acknowledging the turn or step never rewinds the local pose or clip");
        state = std::move(next);
        received = now;
    }
    check(state.player(id).pose.position().x > start.x &&
              state.player(id).timed_animation->clip == CharacterAnimation::Idle,
          "the character turns, walks and finishes braking after release");
}

void prediction_animated_controls()
{
    using namespace lc1;
    TestSaveSlot slot;
    set_turning_profile(slot);
    GameServer server{slot.directory(), dialog_catalog, fixtures, {}};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto const id = client.player_id();
    select_character(client, {1});
    server.simulation().set_time_rate(.01F);
    auto const initial = wait_frame(client, [](auto const &s) { return s.time_rate == .01F; });
    PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement.x = -1;
    auto const seq = client.send({input});
    auto const frame =
        wait_frame(client, [&](auto const &s) { return s.player(id).pose.body_yaw() > 0; });
    auto const &actor = frame.player(id);
    check(frame.players.at(id).input_sequence < seq &&
              actor.pose.position() == initial.player(id).pose.position() &&
              actor.timed_animation &&
              actor.timed_animation->clip == CharacterAnimation::TurnLeft90,
          "a network client previews an in-place turn before the server consumes the input");
}

void prediction_animated_look()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    TestSaveSlot slot;
    set_turning_profile(slot);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    PlayerControls input;
    input.view.mode = ViewMode::ThirdPerson;
    input.view.keyboard_enabled = input.view.mouse_enabled = true;
    input.movement.y = 1;
    world.update(.125F, {{id, input}});
    auto const state = capture_world(world);
    auto frame = state;
    auto expected = state.player(id).pose;
    input.view.look_delta.x = 120;
    input.view.preview(expected, input.movement);
    PlayerPrediction prediction;
    auto const start = PlayerPrediction::Clock::time_point{};
    prediction.submit(1, input, start);
    prediction.apply(world.continent(), id, state, frame, 8, start, start + 125ms);
    world.update(.125F, {{id, input}});
    auto const &preview = frame.player(id);
    auto const &actor = world.player(id);
    auto const displacement = actor.position() - state.player(id).pose.position();
    auto const velocity = glm::vec2{displacement.x, displacement.z} / .125F;
    check(preview.pose.body_yaw() == expected.body_yaw() &&
              actor.body_yaw() == expected.body_yaw() &&
              glm::distance(preview.pose.position(), actor.position()) < .0001F &&
              glm::distance(preview.horizontal_velocity, velocity) < .001F &&
              preview.timed_animation && actor.timed_animation() &&
              preview.timed_animation->clip == actor.timed_animation()->clip &&
              preview.timed_animation->seconds == actor.timed_animation()->seconds,
          "mouse look during a running start stays aligned with the server through the transition");
}

void prediction_walk_cadence()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    constexpr unsigned tick_rate = 15, frame_rate = 120;
    PlayerControls input;
    input.view.mode = ViewMode::FirstPerson;
    input.view.keyboard_enabled = true;
    input.movement.x = -1;
    input.gait = Gait::Walk;
    PlayerPrediction prediction;
    auto state = capture_world(world);
    auto received = PlayerPrediction::Clock::time_point{};
    auto last = state.player(id).pose.position().x;
    float step{};
    // The press follows the last input accepted for tick one. Tick four keeps the
    // previously held input and tick six runs without a published snapshot.
    constexpr unsigned press = 5;

    struct Delivery {
        unsigned frame, tick, acknowledged;
    };

    constexpr Delivery deliveries[]{{11, 1, 4},  {21, 2, 13}, {30, 3, 21}, {39, 4, 21},
                                    {45, 5, 38}, {62, 7, 52}, {70, 8, 61}};
    auto next = std::begin(deliveries);
    for (unsigned i = 0; i < 80; ++i) {
        auto const now = PlayerPrediction::Clock::time_point{} +
                         std::chrono::nanoseconds{1'000'000'000LL * i / frame_rate};
        if (next != std::end(deliveries) && i == next->frame) {
            for (auto tick = state.tick; tick < next->tick; ++tick)
                world.update(1.F / tick_rate, {{id, tick ? input : PlayerControls{}}});
            state = capture_world(world);
            state.tick = next->tick;
            state.players.at(id).input_sequence = next->acknowledged;
            received = now;
            ++next;
        }
        auto frame = state;
        prediction.apply(world.continent(), id, state, frame, tick_rate, received, now);
        auto const x = frame.player(id).pose.position().x;
        if (i == press + 1)
            step = last - x;
        if (i > press)
            check(std::abs(last - x - step) < .0001F,
                  "steady walking keeps its speed across uneven deliveries and acknowledgements");
        last = x;
        prediction.submit(i + 1, i >= press ? input : PlayerControls{}, now);
    }
    auto const speed = world.player(id).horizontal_speed();
    check(speed > 0 && speed < world.player(id).walk_speed() &&
              std::abs(step * frame_rate - speed) < .001F,
          "each first-person strafe step matches the server's reduced walking speed");
}

void prediction_stall()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId id{1};
    auto state = capture_world(world);
    auto frame = state;
    auto const start = state.player(id).pose.position().x;
    auto const speed = state.players.at(id).motion.walk;
    auto const time = PlayerPrediction::Clock::time_point{};
    PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement.x = -1;
    input.gait = Gait::Walk;
    PlayerPrediction prediction;
    prediction.submit(1, input, time);
    prediction.apply(world.continent(), id, state, frame, 10, time, time + 1s);
    check(std::abs(start - frame.player(id).pose.position().x - speed * .25F) < .0001F,
          "walking stops at the prediction horizon when the server stalls");
    world.update(.1F, {{id, input}});
    state = capture_world(world);
    state.tick = 1;
    state.players.at(id).input_sequence = 1;
    prediction.apply(world.continent(), id, state, frame, 10, time + 1s, time + 1s);
    prediction.apply(world.continent(), id, state, frame, 10, time + 1s, time + 1100ms);
    auto const resumed = frame.player(id).pose.position().x;
    prediction.apply(world.continent(), id, state, frame, 10, time + 1s, time + 1150ms);
    check(std::abs(resumed - frame.player(id).pose.position().x - speed * .05F) < .0001F,
          "after a long stall a fresh snapshot restores normal prediction");
}

void prediction_reconciliation()
{
    using namespace lc1;
    using namespace std::chrono_literals;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto server = capture_world(world);
    PlayerId const id{1};
    PlayerPrediction prediction;
    auto const time = PlayerPrediction::Clock::time_point{};
    PlayerControls input;
    input.view.mode = ViewMode::FirstPerson;
    input.view.keyboard_enabled = input.view.mouse_enabled = true;
    input.view.look_delta.x = -100;
    input.movement.y = 1;
    prediction.submit(1, input, time);
    auto frame = server;
    prediction.apply(world.continent(), id, server, frame, 10, time, time + 50ms);
    auto const first = frame.player(id).pose;
    input.movement = {};
    input.view.look_delta.x = 30;
    prediction.submit(2, input, time + 50ms);
    auto expected = first;
    input.view.preview(expected, {});
    prediction.apply(world.continent(), id, server, frame, 10, time, time + 120ms);
    check(frame.player(id).pose.position() == first.position() && !frame.player(id).moving,
          "the local release stops the player even while a snapshot is delayed");
    // Server accepted the turn but a collision prevented translation.
    server.tick = 1;
    server.players.at(id).input_sequence = 1;
    server.local_player(id).pose.world_transform.rotation.y = first.body_yaw();
    auto const target = server.player(id).pose.position();
    frame = server;
    prediction.apply(world.continent(), id, server, frame, 10, time + 120ms, time + 120ms);
    check(frame.player(id).pose.body_yaw() == expected.body_yaw() &&
              frame.player(id).pose.position() == first.position() && first.position() != target,
          "partial acknowledgement replays only the remaining turn and avoids a position snap");
    prediction.apply(world.continent(), id, server, frame, 10, time + 120ms, time + 170ms);
    auto const midway = glm::distance(frame.player(id).pose.position(), target);
    check(midway > 0 && midway < glm::distance(first.position(), target) &&
              frame.player(id).horizontal_velocity == glm::vec2{},
          "correcting a rejected step moves the pose without animating a reverse step");
    prediction.apply(world.continent(), id, server, frame, 10, time + 120ms, time + 230ms);
    check(frame.player(id).pose.position() == target,
          "a held stop leaves no prediction drift after correction");
    server.players.at(id).character_id = {2};
    ++server.tick;
    frame = server;
    prediction.apply(world.continent(), id, server, frame, 10, time + 240ms, time + 260ms);
    check(frame.player(id).pose.position() == server.player(id).pose.position() &&
              frame.player(id).pose.body_yaw() == server.player(id).pose.body_yaw(),
          "a new character never inherits the previous character's unacknowledged turn");
}

void construction_wall_network()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &builder = *std::ranges::find(data.characters, data.session.players.front().character,
                                       &SerializedCharacter::keyid);
    // Leave the wall footprint clear of the fixture's nearby recruit.
    builder.x = 35;
    builder.z = 1;
    builder.bag = {{game::stone.keyid, 2}};
    auto &guard = *std::ranges::find(data.characters, 2U, &SerializedCharacter::keyid);
    guard.x = builder.x + 3;
    guard.z = builder.z;
    guard.companion_order = CompanionOrder::Follow;
    BuildSite gap{.id = 13,
                  .party = 0,
                  .kind = BuildKind::StoneWall,
                  .x = builder.x,
                  .y = 0,
                  .z = builder.z - 3,
                  .turns = 0,
                  .cost = {0, .25F, 2},
                  .town = 1,
                  .durability = 0};
    // The builder can reach the gap, the gate behind them and the bell to the left.
    BuildSite gate{14, 0, BuildKind::Gate, builder.x, 0, builder.z + 2, 0, {1, 1}, 1, 1};
    BuildSite bell{15, 0, BuildKind::Bell, builder.x - 2.5F, 0, builder.z, 0, {1, 1}, 1, 1};
    BuildSite armory{16, 0, BuildKind::Armory, 46, 0, 6, 0, {0, 1, 1}, 1, 1};
    for (auto *site : {&gate, &bell, &armory})
        site->town = gap.town;
    armory.contents = {game::arrow.keyid, game::stone.keyid};
    data.session.construction = Construction{17, {gap, gate, bell, armory}, true, true};
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    GameClient viewer{server.endpoint(), fixtures, dialog_catalog};
    auto initial = select_character(client, {builder.keyid});
    auto site = [](WorldSnapshot const &s, unsigned id) -> BuildSite const & {
        auto const it = std::ranges::find(s.sites, id, &BuildSite::id);
        check(it != s.sites.end(), "the snapshot retains the defense site ID");
        return *it;
    };
    auto blocked = [](GameClient const &receiver, WorldSnapshot const &s, BuildSite const &target) {
        return WorldCollision{receiver.continent(), {}, {}, &s.terrain}.segment_blocked(
            target.position() + glm::vec3{0, 1, 2.5F}, target.position() + glm::vec3{0, 1, -2.5F},
            0);
    };
    check(site(initial, gap.id).town.value() == 1 &&
              site(initial, gap.id).durability.value() == 0 && !blocked(client, initial, gap) &&
              !site(initial, gate.id).open.value() && blocked(client, initial, gate),
          "the initial packet leaves the breach open but blocks the closed gate");
    PlayerControls controls;
    controls.build = BuildInput{.action = BuildAction::Deliver, .site = gap.id, .hammer = true};
    client.send({.controls = controls});
    auto rebuilt = wait_frame(viewer, [&](auto const &s) { return site(s, gap.id).complete(); });
    check(site(rebuilt, gap.id).town.value() == 1 &&
              site(rebuilt, gap.id).durability.value() == 100 && blocked(viewer, rebuilt, gap),
          "a second TCP client receives the same rebuilt wall and solid collision");
    auto done = wait_frame(client, [&](auto const &s) { return site(s, gap.id).complete(); });
    check(!done.player(client.player_id()).bag.quantity_of(game::stone.keyid),
          "the server consumes only the rebuilding party's stone");

    controls.build = BuildInput{.action = BuildAction::Operate, .site = gate.id};
    client.send({.controls = controls});
    auto opened = wait_frame(viewer, [&](auto const &s) { return site(s, gate.id).open.value(); });
    check(!blocked(viewer, opened, gate), "opening a gate also opens the remote collision");
    controls.build = BuildInput{.action = BuildAction::Assign, .site = gate.id};
    client.send({.controls = controls});
    wait_frame(viewer, [&](auto const &s) {
        return std::ranges::contains(site(s, gate.id).guards.value(), guard.keyid);
    });
    controls.build = BuildInput{.action = BuildAction::Operate, .site = bell.id};
    client.send({.controls = controls});
    auto alarmed = [&](WorldSnapshot const &s) {
        auto const *alert = s.nearest_defense(bell.position());
        return alert && alert->town == bell.town.value() && alert->phase == DefensePhase::Alarm &&
               alert->guards == 1 && alert->arrows == 1 && alert->stone == 1 &&
               site(s, bell.id).lit.value() && !site(s, gate.id).open.value() &&
               std::ranges::contains(site(s, gate.id).guards.value(), guard.keyid);
    };
    auto alarm = wait_frame(viewer, alarmed);
    check(blocked(viewer, alarm, gate) && !blocked(viewer, opened, gate),
          "the alarm closes the gate on the viewer without changing the earlier snapshot");

    Save::write(slot.directory(), server.simulation().save_data().get());
    GameServer restored{slot.directory(), dialog_catalog, fixtures};
    GameClient reconnected{restored.endpoint(), fixtures, dialog_catalog};
    auto const resumed = reconnected.presentation_snapshot();
    check(alarmed(resumed) && blocked(reconnected, resumed, gate) &&
              blocked(reconnected, resumed, gap) &&
              site(resumed, armory.id).contents == armory.contents,
          "a fresh TCP snapshot restores the saved alarm, garrison, stores and both obstacles");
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
    auto chest = [](BuildSite const &site) { return site.kind == BuildKind::Chest; };
    auto plan =
        wait_for(simulation, [&](auto const &s) { return std::ranges::any_of(s.sites, chest); });
    auto id = std::ranges::find_if(plan->sites, chest)->id;
    send({.action = BuildAction::Deliver, .site = id, .hammer = true});
    wait_for(simulation, [&](auto const &s) {
        return std::ranges::find(s.sites, id, &BuildSite::id)->complete();
    });
    auto const deposit =
        send({.action = BuildAction::Deliver, .site = id, .item = game::wood.keyid});
    auto state = wait_for(simulation, [&](auto const &s) { return s.tick > deposit.tick + 3; });
    check(std::ranges::count_if(state->sites, chest) == 1 &&
              std::ranges::find_if(state->sites, chest)->contents ==
                  std::vector<unsigned>{game::wood.keyid} &&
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
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    auto &simulation = server.simulation();
    GameClient leader{server.endpoint(), fixtures, dialog_catalog};
    GameClient member{server.endpoint(), fixtures, dialog_catalog};
    check(leader.player_id() != member.player_id() &&
              leader.presentation_snapshot().players.empty() &&
              member.presentation_snapshot().players.empty(),
          "no seat is bound on connect, even on an older save");
    select_character(leader, {1});
    select_character(member, {2});
    auto const talk =
        leader.send({.controls = {.view = {.keyboard_enabled = true}, .interact = true}});
    auto const nod = member.send({.controls = {.nod = true}});
    auto const host = wait_for(simulation, [&](WorldSnapshot const &state) {
        return state.players.at(leader.player_id()).input_sequence == talk &&
               state.players.at(member.player_id()).input_sequence == nod;
    });
    auto const a = wait_frame(leader, [&](auto const &s) { return s.tick >= host->tick; });
    auto const b = wait_frame(member, [&](auto const &s) { return s.tick >= host->tick; });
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

void tree_species_snapshot()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.trees = std::vector{
        Tree{.keyid = 31,
             .definition = {.species = TreeSpecies::Birch},
             .instance = {.position = {12, 0, 50}}},
        Tree{.keyid = 32,
             .definition = {.cuts_required = 2, .landscape = true, .species = TreeSpecies::Willow},
             .instance = {.position = {-16, 0, 50}, .cuts = 1}}};
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto check_trees = [&](WorldSnapshot const &frame) {
        for (auto const &expected : data.session.trees.value()) {
            auto const tree = std::ranges::find(frame.trees, expected.keyid, &Tree::keyid);
            check(tree != frame.trees.end() &&
                      tree->definition.species.value() == expected.definition.species.value() &&
                      tree->instance.cuts == expected.instance.cuts,
                  "the client receives the species and cut stage of each tree");
            check(frame.terrain.managed_tree(expected.position()) ==
                      expected.definition.landscape.value(),
                  "only the cut landscape tree replaces a generated tree");
        }
    };
    check_trees(client.presentation_snapshot());
    check_trees(select_character(client, {1}));
}

void journal_snapshot()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    // A companion merchant with the existing four answers also exercises the fifth reply.
    for (auto &actor : data.characters) {
        if (actor.keyid == 100025)
            actor.x = 40;
        if (actor.keyid == 2) {
            actor.x = 0;
            actor.z = 62;
            actor.bag = {{game::grain.keyid, 1}};
        }
    }
    data.parties.push_back({4, 1, 0, {}, {}});
    data.parties.back().raid_zone = RaidZone{0, 64, 5};
    data.parties.push_back({5, 1, 0, {}, {}});
    data.parties.back().raid_zone = RaidZone{40, 64, 5};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->raid_zone = RaidZone{70, 64, 5};
    data.session.campaign = Campaign{.hour = 9,
                                     .markets = {{2, 0, 0, 0, 0}},
                                     .camps = {{4, 1, 1, 19, 0}, {5, 1, 1, 11, 0}, {3, 0, 0, 0, 0}},
                                     .reports = {},
                                     .wounded = {},
                                     .horses = {}};
    data.session.campaign->journal.value().push_back(
        {1, QuestKind::Bounty, 4, 19, {{QuestStage::Accepted, 7}, {QuestStage::Secured, 8}}, 2});
    data.session.campaign->journal.value().push_back(
        {1, QuestKind::Bounty, 5, 11, {{QuestStage::Accepted, 7}, {QuestStage::Secured, 8}}, 2});
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    check(client.presentation_snapshot().campaign->journal.value().empty(),
          "unbound clients receive no character's journal");
    auto const bound = select_character(client, {1});
    auto const id = client.player_id();
    auto const coins = bound.player(id).bag.quantity_of(game::moneta.keyid);
    auto submit = [&](PlayerControls controls) {
        auto const sequence = client.send({.controls = std::move(controls)});
        return wait_frame(client, [&](auto const &frame) {
            return frame.players.at(id).input_sequence == sequence;
        });
    };
    auto reply = [&](WorldSnapshot const &frame, std::string_view choice) {
        auto const &dialog = frame.players.at(id).dialog;
        check(dialog.has_value(), "client receives the merchant conversation");
        auto const &options = dialog->responses;
        auto const it = std::ranges::find(options, choice);
        check(it != options.end(), "the requested bounty reply reaches the client");
        auto const index = static_cast<int>(it - options.begin());
        auto turn = submit({.response_index = index});
        if (choice == "bounty_next")
            return turn;
        auto const &player = turn.players.at(id);
        auto const &line = turn.player(id).speech;
        check(player.dialog && player.dialog->speaker == player.character_id &&
                  player.dialog->responses.empty() && line && line->choice_id == choice &&
                  !turn.character({2}).speech,
              "the client sees its own reply before the merchant's answer");
        if (choice == "bounty_collect") {
            check(turn.player(id).bag.quantity_of(game::moneta.keyid) == coins + 19 &&
                      turn.campaign->journal.value().front().closed(),
                  "choosing to collect pays the player before the receipt is spoken");
            auto const repeated = submit({.response_index = index});
            check(repeated.player(id).speech && repeated.player(id).speech->choice_id == choice &&
                      repeated.player(id).bag.quantity_of(game::moneta.keyid) == coins + 19,
                  "repeating the reply during the player's line cannot pay twice");
        }
        return submit({.advance_dialog = true});
    };
    auto const greeting = submit({.interact = true});
    auto const terms = reply(greeting, "bounty_ask");
    auto const &speech = terms.character({2}).speech;
    check(speech && speech->bounty && speech->bounty->status == DialogBounty::Status::Payable &&
              speech->bounty->camp == 4 && speech->bounty->reward == 19 &&
              terms.player(id).bag.quantity_of(game::moneta.keyid) == coins,
          "the client sees the earned bounty before choosing to collect");
    auto const paid = reply(terms, "bounty_collect");
    auto const &receipt = paid.character({2}).speech;
    auto const &journal = paid.campaign->journal.value();
    check(receipt && receipt->bounty && receipt->bounty->status == DialogBounty::Status::Paid &&
              paid.player(id).bag.quantity_of(game::moneta.keyid) == coins + 19 &&
              journal.size() == 2 && journal.front().issuer == 2 &&
              !journal.front().notes.empty() && journal.front().notes.front().hour == 7 &&
              journal.front().notes.back().stage == QuestStage::Paid,
          "advancing to the receipt preserves the payment and dated quest history over TCP");
    check(!journal.back().closed() && paid.campaign->camps[1].contractor == 1 &&
              paid.campaign->camps[1].reward == 11,
          "another payable contract with the same merchant remains outstanding");
    auto const next = reply(reply(paid, "bounty_back"), "bounty_ask");
    auto const offered = reply(next, "bounty_next");
    auto const &lead = offered.campaign->journal.value().back();
    auto const &quote = offered.character({2}).speech;
    check(quote && quote->instant && quote->bounty && quote->bounty->camp == 3 &&
              lead.kind == QuestKind::Bounty && lead.target == 3 && lead.issuer == 2 &&
              lead.notes.back().stage == QuestStage::Heard &&
              !offered.campaign->camps.back().contractor,
          "a newly spoken quote reaches the client as a lead, without taking the contract");
    submit({.interact = true});
    auto const other = select_character(client, {100024});
    check(other.campaign->journal.value().empty() &&
              !server.simulation().snapshot()->campaign->journal.value().empty(),
          "switching characters clears personal notes on the client only");
}

void selection_messages()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    select_character(client, {1});
    auto const sequence =
        client.send({.controls = {.formation_orders = {{.action = FormationAction::Order,
                                                        .members = {2},
                                                        .order = FormationOrder::Move,
                                                        .point = {2, 55}}}}});
    auto frame = wait_frame(client, [&](auto const &s) {
        return s.players.at(client.player_id()).input_sequence == sequence;
    });
    auto const &party = frame.party(1);
    auto const *order = party.order_for(2);
    check(party.formations().empty() && order && order->order == FormationOrder::Move &&
              order->x == 2 && order->z == 55,
          "a selected companion receives the order over TCP without creating group one");
}

void observer_interest()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    CharacterId const home{1}, companion{2}, stranger{100024};
    for (auto &actor : data.characters) {
        actor.bag = {{game::wood.keyid, 3}};
        if (actor.keyid == home.value)
            actor.x = -300;
        if (actor.keyid == companion.value)
            actor.x = 610;
        if (actor.keyid == stranger.value)
            actor.x = 620;
    }
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient a{server.endpoint(), fixtures, dialog_catalog};
    GameClient b{server.endpoint(), fixtures, dialog_catalog};
    auto lobby = a.presentation_snapshot();
    check(lobby.characters.empty() && lobby.character_count() == data.characters.size() &&
              !lobby.character(stranger).name.empty() && !lobby.character(stranger).dead &&
              lobby.character(stranger).bag.quantities().empty(),
          "unbound clients receive the public selection roster without live actors or bags");

    auto solo = select_character(a, home);
    check(solo.character(companion).bag.quantity_of(game::wood.keyid) == 3 &&
              solo.character(stranger).bag.quantities().empty(),
          "party inspection works beyond the simulation's full-rate area");
    select_character(b, stranger);
    auto seq =
        b.send({.controls = {.nod = true}, .drop = DropRequest{stranger, {game::wood.keyid, 1}}});
    auto local = wait_frame(b, [&](auto const &s) {
        return s.players.at(b.player_id()).input_sequence == seq && !s.dropped_items.empty();
    });
    auto distant = wait_frame(a, [&](auto const &s) { return s.tick >= local.tick; });
    auto const &other = distant.character(stranger);
    check(distant.controlled(stranger) && distant.character_count() == lobby.character_count() &&
              other.name == lobby.character(stranger).name && other.bag.quantities().empty() &&
              !other.main_hand && other.equipment.empty() && !other.nod_sequence &&
              distant.dropped_items.empty() && !local.dropped_items.empty() &&
              local.character(stranger).bag.quantity_of(game::wood.keyid) == 2 &&
              local.character(home).bag.quantities().empty(),
          "remote players keep their public identity but each peer gets its own area");
    check(distant.character(companion).bag.quantity_of(game::wood.keyid) == 3 &&
              std::abs(distant.character(companion).pose.position().x - 610.F) < .001F,
          "a distant party member is still inspectable");
    auto near = select_character(a, companion);
    check(near.character(stranger).nod_sequence == 1 && near.character(stranger).main_hand &&
              near.character(stranger).bag.quantity_of(game::wood.keyid) == 2 &&
              near.dropped_items.size() == 1 && near.character(stranger).model == other.model,
          "changing focus brings the current state and nearby items into view");
    auto returned = select_character(a, home);
    check(returned.character(stranger).bag.quantities().empty() &&
              !returned.character(stranger).main_hand && returned.dropped_items.empty() &&
              near.character(stranger).bag.quantity_of(game::wood.keyid) == 2 &&
              server.simulation().snapshot()->character(stranger).bag.quantity_of(
                  game::wood.keyid) == 2,
          "leaving removes detail without altering earlier views or the server");
}

void interest_campaign()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    CharacterId const owner{1}, rider{100024}, vendor{100025};
    auto &shop = *std::ranges::find(data.characters, vendor.value, &SerializedCharacter::keyid);
    shop.x = 640;
    shop.z = 64;
    data.session.campaign = Campaign{.hour = 9,
                                     .markets = {{vendor.value, 0, 0, 0, 0}},
                                     .camps = {},
                                     .reports = {},
                                     .wounded = {},
                                     .horses = {{1, owner.value, 0, 600, 0, 64, 0},
                                                {2, rider.value, rider.value, 620, 0, 64, 0}}};
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto home = select_character(client, owner);
    check(
        home.campaign->horse_for(owner.value) && !home.campaign->horse_for(rider.value) &&
            home.character(vendor).pose.position().x == 640 &&
            !std::ranges::contains(*home.party_markers, rider, &WorldSnapshot::PartyMarker::leader),
        "public market coordinates and an owned horse survive filtering without distant riders");
    auto market = select_character(client, vendor);
    check(market.campaign->horse_for(rider.value) &&
              std::ranges::contains(market.characters, rider.value, &CharacterSnapshot::keyid) &&
              std::ranges::contains(*market.party_markers, rider,
                                    &WorldSnapshot::PartyMarker::leader),
          "a nearby mounted leader arrives with its pose, horse and party marker");
}

void camp_reinforcement()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->raid_zone = RaidZone{0, 64, 7};
    data.session.campaign = Campaign{.hour = 9,
                                     .markets = {},
                                     .camps = {{3, 0, 0, 0, 23.95}},
                                     .reports = {},
                                     .wounded = {},
                                     .horses = {}};
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    // Connect before the first tick, then cross the camp's 24-hour boundary.
    settings.world = {.tick_rate = 10, .time_scale = .01F, .seconds_per_hour = 1};
    GameServer server{slot.directory(), dialog_catalog, fixtures, settings};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto const before = client.presentation_snapshot();
    client.transfer_control({1});
    server.simulation().set_time_rate(1);
    auto const updated = wait_frame(client, [&](auto const &s) {
        return s.controlled({1}) && s.character_count() > before.character_count();
    });
    auto const &members = updated.party(3).members();
    auto const recruit = std::ranges::find_if(
        members, [&](CharacterId id) { return !before.party(3).has_member(id); });
    check(recruit != members.end() && updated.character_count() == before.character_count() + 1 &&
              std::ranges::contains(updated.characters, recruit->value, &CharacterSnapshot::keyid),
          "the camp reinforcement arrives with the new roster and its nearby pose");
    auto const next = wait_frame(client, [&](auto const &s) { return s.tick > updated.tick; });
    check(updated.character(*recruit).model &&
              next.character(*recruit).model == updated.character(*recruit).model &&
              next.party(3).has_member(*recruit),
          "the following delta keeps the reinforcement and its model");
}

void interest_prefetch()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &viewer = *std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid);
    viewer.x = 0;
    viewer.z = 64;
    viewer.base_walk_speed = 80;
    for (auto &actor : data.characters) {
        if (actor.keyid == 100024 || actor.keyid == 100025) {
            actor.x = actor.keyid == 100024 ? 620 : -620;
            actor.z = viewer.z;
            actor.patrol = false;
        }
    }
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto detailed = [](WorldSnapshot const &frame, std::uint32_t id) {
        return std::ranges::contains(frame.characters, id, &CharacterSnapshot::keyid);
    };
    auto const initial = select_character(client, {1});
    check(!detailed(initial, 100024) && !detailed(initial, 100025),
          "idle observers do not stream distant actors");
    auto const seq = client.send(
        {.controls = {.view = {.keyboard_enabled = true}, .movement = {1, 0}, .gait = Gait::Walk}});
    auto const approaching = wait_frame(client, [&](auto const &frame) {
        return frame.players.at(client.player_id()).input_sequence == seq;
    });
    client.send({});
    check(detailed(approaching, 100024) && !detailed(approaching, 100025) &&
              glm::distance(approaching.player(client.player_id()).pose.position(),
                            approaching.character({100024}).pose.position()) >
                  CharacterSnapshot::residency_distance,
          "fast travel streams actors ahead before residency without widening the rear radius");
}

void interest_crossing()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    CharacterId const runner{100024};
    auto &record = *std::ranges::find(data.characters, runner.value, &SerializedCharacter::keyid);
    record.x = CharacterSnapshot::residency_distance - .15F;
    record.bag = {{game::wood.keyid, 2}};
    Save::write(slot.directory(), data);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient viewer{server.endpoint(), fixtures, dialog_catalog};
    GameClient mover{server.endpoint(), fixtures, dialog_catalog};
    select_character(viewer, {1});
    select_character(mover, runner);
    auto visible = [&](WorldSnapshot const &s) {
        return std::ranges::contains(s.characters, runner.value, &CharacterSnapshot::keyid);
    };
    auto inside =
        wait_frame(viewer, [&](auto const &s) { return s.controlled(runner) && visible(s); });
    mover.send({.controls = {.view = {.keyboard_enabled = true}, .movement = {1, 0}}});
    auto outside = wait_frame(viewer, [&](auto const &s) { return !visible(s); });
    check(outside.controlled(runner) && outside.character(runner).bag.quantities().empty() &&
              inside.character(runner).bag.quantity_of(game::wood.keyid) == 2,
          "a moving player crossing the AOI is demoted to a roster entry");
    mover.send(
        {.controls = {.view = {.keyboard_enabled = true}, .movement = {-1, 0}, .nod = true}});
    auto reentered = wait_frame(viewer, visible);
    mover.send({});
    auto const &actor = reentered.character(runner);
    check(actor.moving && actor.horizontal_velocity.x < 0 && actor.horizontal_velocity.y == 0,
          "the observer receives the returning runner's westward velocity on re-entry");
    check(actor.nod_sequence == 1 && actor.bag.quantity_of(game::wood.keyid) == 2 &&
              actor.pose.position().x > CharacterSnapshot::visibility_distance &&
              actor.pose.position().x <= CharacterSnapshot::residency_distance,
          "re-entry supplies the new pose directly without interpolating from a summary");
}

void reconnect_player()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    auto &host = server.simulation();
    check(host.snapshot()->players.empty(), "server starts without occupied characters");
    GameClient waiting{server.endpoint(), fixtures, dialog_catalog};
    CharacterId const role{1};
    {
        GameClient client{server.endpoint(), fixtures, dialog_catalog};
        auto initial = select_character(client, role);
        auto start = initial.character(role).pose.position();
        auto initial_bytes = client.received_bytes();
        auto movement =
            client.send({.controls = {.view = {.keyboard_enabled = true}, .movement = {0, 1}}});
        auto frame = wait_frame(client, [&](auto const &s) {
            return s.players.at(client.player_id()).input_sequence == movement &&
                   s.character(role).pose.position().z < start.z;
        });
        check(client.received_bytes() > initial_bytes &&
                  initial.character(role).pose.position() == start &&
                  frame.character(role).model == initial.character(role).model,
              "received updates advance a stable client roster without mutating old snapshots");
        waiting.transfer_control(role);
        auto occupied =
            wait_frame(waiting, [&](auto const &s) { return s.tick >= frame.tick + 3; });
        check(occupied.controlled(role) && occupied.players.size() == 1 &&
                  occupied.player(client.player_id()).keyid == role.value,
              "another connection cannot take an occupied character");
        check(host.save_data().get().session.players.empty(),
              "a live connection is not a saved player binding");
    }
    auto released = wait_frame(waiting, [&](auto const &s) { return !s.controlled(role); });
    auto stopped = wait_for(
        host, [&](auto const &s) { return s.tick > released.tick && !s.character(role).moving; });
    auto still = wait_for(host, [&](auto const &s) { return s.tick >= stopped->tick + 4; });
    check(still->character(role).pose.position() == stopped->character(role).pose.position(),
          "after deceleration the idle NPC does not continue the disconnected player's movement");
    select_character(waiting, role);
    auto seq = waiting.send({.controls = {.nod = true}});
    auto current = wait_frame(waiting, [&](auto const &s) {
        return s.players.at(waiting.player_id()).input_sequence == seq;
    });
    check(current.character(role).nod_sequence == 1,
          "a waiting player can take the released role and send input");
}

void simultaneous_selection()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient a{server.endpoint(), fixtures, dialog_catalog};
    GameClient b{server.endpoint(), fixtures, dialog_catalog};
    a.transfer_control({1});
    b.transfer_control({1});
    auto owner = wait_frame(a, [](auto const &w) { return w.controlled({1}); });
    auto peer = wait_frame(b, [&](auto const &w) { return w.tick >= owner.tick + 2; });
    check(peer.players.size() == 1 && peer.players.begin()->first == owner.players.begin()->first,
          "both observers see the same winner of competing claims");
    auto &other = peer.players.contains(a.player_id()) ? b : a;
    auto both = select_character(other, {2});
    check(both.players.size() == 2 && both.controlled({1}) && both.controlled({2}),
          "a rejected connection can still select an available character");
}

void concurrent_connections()
{
    using namespace lc1;
    TestSaveSlot slot;
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    auto const endpoint = server.endpoint();
    GameClient observer{endpoint, fixtures, dialog_catalog};
    auto play = [&](CharacterId role) {
        GameClient client{endpoint, fixtures, dialog_catalog};
        auto const initial = select_character(client, role);
        auto const id = client.player_id();
        auto const nod = initial.player(id).nod_sequence;
        auto const seq = client.send({.controls = {.nod = true}});
        auto frame = wait_frame(
            client, [&](auto const &s) { return s.players.at(id).input_sequence == seq; });
        check(frame.player(id).keyid == role.value && frame.player(id).nod_sequence == nod + 1,
              "each connection receives its own action and acknowledgement");
        return id;
    };
    auto a = std::async(std::launch::async, play, CharacterId{1});
    auto b = std::async(std::launch::async, play, CharacterId{2});
    auto churn = std::async(std::launch::async, [&] {
        for (int i = 0; i < 4; ++i) {
            GameClient client{endpoint, fixtures, dialog_catalog};
            auto tick = client.presentation_snapshot().tick;
            wait_frame(client, [&](auto const &frame) { return frame.tick > tick; });
        }
    });
    check(a.get() != b.get(), "concurrent handshakes allocate distinct player identities");
    churn.get();
    auto const released =
        wait_for(server.simulation(), [](auto const &frame) { return frame.players.empty(); });
    wait_frame(observer, [&](auto const &frame) {
        return frame.tick >= released->tick && frame.players.empty();
    });
    select_character(observer, {1});
    auto seq = observer.send({.controls = {.nod = true}});
    wait_frame(observer, [&](auto const &frame) {
        return frame.players.at(observer.player_id()).input_sequence == seq;
    });
}

void temporary_patrol_control()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto seed = Save{slot.directory()}.data();
    CharacterId const captain{100024};
    auto &trader = *std::ranges::find(seed.characters, captain.value, &SerializedCharacter::keyid);
    trader.patrol = true;
    trader.x = 0;
    trader.z = 32;
    trader.journey =
        Journey{1, 0, .2F, {{0, 0, 32, 1, false, 2, true}, {6, 0, 32, 6, false, 2, false}}};
    Save::write(slot.directory(), seed);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    select_character(client, captain);
    Save::write(slot.directory(), server.simulation().save_data().get());
    Save const restored{slot.directory()};
    auto const &record = restored.characters().at(captain.value);
    auto const &journey = record.journey.value();
    check(restored.players().empty() && record.patrol && journey && journey->stops.size() == 2 &&
              journey->stops.front().market == 2 && journey->stops.front().sell_grain,
          "a saved world retains the trader's route without a player reservation");
    auto released = select_character(client, {1});
    auto const x = released.character(captain).pose.position().x;
    wait_frame(client, [&](auto const &frame) {
        return !frame.controlled(captain) && frame.character(captain).pose.position().x > x;
    });
}

void control_transfer_requests_are_consumed_once()
{
    TestSaveSlot checkpoint{lc1::game::sword.keyid};
    auto seed = lc1::Save{checkpoint.directory()}.data();
    auto &distant = *std::ranges::find(seed.characters, 100024U, &lc1::SerializedCharacter::keyid);
    distant.x = -635;
    distant.z = -630;
    lc1::Save::write(checkpoint.directory(), seed);
    lc1::GameServer server{checkpoint.directory(), dialog_catalog, fixtures};
    auto &simulation = server.simulation();
    lc1::GameClient connection{server.endpoint(), fixtures, dialog_catalog};
    select_character(connection, {1});
    auto const original = simulation.snapshot()->players.at(connection.player_id()).character_id;
    auto const second = lc1::CharacterId{2};
    auto const third = lc1::CharacterId{100024};
    auto const before = connection.presentation_snapshot();
    connection.transfer_control(second);
    auto const first_change = wait_for(simulation, [&](auto const &state) {
        return state.players.at(connection.player_id()).character_id == second;
    });
    connection.transfer_control(third);
    auto const next_change = wait_for(simulation, [&](auto const &state) {
        return state.tick > first_change->tick &&
               state.players.at(connection.player_id()).character_id == third;
    });
    auto const following_tick = wait_for(
        simulation, [&](auto const &state) { return state.tick >= next_change->tick + 1; });
    check(following_tick->players.at(connection.player_id()).character_id == third,
          "a consumed transfer request does not return on the next tick");
    auto const settled = wait_for(
        simulation, [&](auto const &state) { return state.tick >= next_change->tick + 6; });
    check(settled->players.at(connection.player_id()).character_id == third &&
              settled->players.at(connection.player_id()).character_id != original,
          "successive control transfers do not replay an earlier request");
    auto const after = wait_frame(connection, [&](auto const &s) {
        return s.player(connection.player_id()).keyid == third.value;
    });
    check(before.character(third).model == after.player(connection.player_id()).model &&
              before.player(connection.player_id()).keyid == original.value &&
              after.character(original).keyid == original.value &&
              after.character_count() == before.character_count(),
          "control transfer preserves distant roster entries and the old client frame");
    connection.send({.controls = {.crouch = true}});
    auto const crouched = wait_for(simulation, [&](auto const &state) {
        return state.player(connection.player_id()).crouch_amount == 1;
    });
    check(crouched->player(connection.player_id()).keyid == third.value &&
              crouched->character(second).crouch_amount == 0,
          "held crouch follows the current player binding after control transfer");
    connection.send({});
    wait_for(simulation, [&](auto const &state) {
        return state.player(connection.player_id()).crouch_amount == 0;
    });
}

void transfer_discards_old_input()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto seed = Save{slot.directory()}.data();
    CharacterId const target{2};
    auto &other = *std::ranges::find(seed.characters, target.value, &SerializedCharacter::keyid);
    other.main_hand = 0;
    other.bag = {{game::flashlight.keyid, 1}, {game::wood.keyid, 1}};
    Save::write(slot.directory(), seed);
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto const id = client.player_id();
    select_character(client, {1});
    client.transfer_control(target);
    // The server can change the binding before the client presents its next frame.
    auto const changed = wait_for(server.simulation(), [&](auto const &state) {
        return state.players.at(id).character_id == target;
    });
    auto const stale =
        client.send({.controls = {.crouch = true, .nod = true},
                     .equipment = EquipmentRequest{target, game::flashlight.keyid, true},
                     .drop = DropRequest{target, {game::wood.keyid, 1}}});
    auto const ack = wait_frame(client, [&](auto const &state) {
        auto const &p = state.players.at(id);
        return p.input_sequence == stale && state.tick > p.input_tick;
    });
    auto const &actor = ack.player(id);
    check(
        actor.keyid == target.value && actor.crouch_amount == 0 &&
            actor.nod_sequence == changed->player(id).nod_sequence &&
            actor.bag.quantity_of(game::flashlight.keyid) == 1 &&
            actor.bag.quantity_of(game::wood.keyid) == 1,
        "old controls and inventory commands are acknowledged without acting on the new character");

    client.transfer_control({0}); // An unknown target leaves the current binding intact.
    auto const fresh = client.send({.controls = {.nod = true}});
    auto const kept = wait_frame(
        client, [&](auto const &state) { return state.players.at(id).input_sequence == fresh; });
    check(fresh == stale + 1 && kept.player(id).keyid == target.value &&
              kept.player(id).nod_sequence == actor.nod_sequence + 1,
          "a rejected transfer preserves input and sequence numbers on the displayed character");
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
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    auto &simulation = server.simulation();
    GameClient connection{server.endpoint(), fixtures, dialog_catalog};
    select_character(connection, {id});
    auto const before = simulation.snapshot();
    connection.send(
        {.equipment = EquipmentRequest{CharacterId{id}, game::iron_helmet.keyid, true}});
    connection.send({.equipment = EquipmentRequest{CharacterId{id}, game::flashlight.keyid, true}});
    auto const released = connection.send({});
    auto const equipped = wait_for(simulation, [&](auto const &state) {
        return state.players.at(connection.player_id()).input_sequence >= released;
    });
    check(equipped->player(connection.player_id()).equipment.contains(EquipmentType::Head),
          "equipping the flashlight must preserve the preceding helmet request");
    check(equipped->player(connection.player_id()).main_hand == game::flashlight.keyid,
          "equipment request survives a release frame before its simulation tick");
    auto const frame = interpolate_world(*before, *equipped, 0);
    auto const &shown = frame.player(connection.player_id());
    check(shown.main_hand == game::flashlight.keyid &&
              shown.equipment.at(EquipmentType::Head) == game::iron_helmet.keyid &&
              shown.bag.quantity_of(game::flashlight.keyid) == 0 &&
              before->player(connection.player_id()).bag.quantity_of(game::flashlight.keyid) == 1,
          "the first interpolated frame uses the new slots and inventory from the same tick");
    connection.send({.controls = {.swing_weapon = true}});
    auto const clicked = connection.send({});
    auto const lit = wait_for(simulation, [&](auto const &state) {
        return state.players.at(connection.player_id()).input_sequence >= clicked;
    });
    auto const later =
        wait_for(simulation, [&](auto const &state) { return state.tick >= lit->tick + 2; });
    check(lit->player(connection.player_id()).flashlight_on &&
              later->player(connection.player_id()).flashlight_on,
          "left-click tool use survives release and is consumed once");
    connection.send({.drop = DropRequest{CharacterId{id}, {game::wood.keyid, 1}}});
    connection.send({.drop = DropRequest{CharacterId{id}, {game::wood.keyid, 1}}});
    auto const after_drop = connection.send({});
    auto const dropped = wait_for(simulation, [&](auto const &state) {
        auto const &ack = state.players.at(connection.player_id());
        return ack.input_sequence >= after_drop && state.tick >= ack.input_tick + 2;
    });
    auto received =
        wait_frame(connection, [&](auto const &state) { return state.tick >= dropped->tick; });
    auto const &actor = received.player(connection.player_id());
    check(actor.bag.quantity_of(game::wood.keyid) == 1 && actor.flashlight_on &&
              actor.equipment.at(EquipmentType::Head) == game::iron_helmet.keyid &&
              received.dropped_items.size() == 2,
          "the client reconstructs inventory, equipment and dropped items from deltas");
    check(dropped->dropped_items.size() == 2 &&
              dropped->player(connection.player_id()).bag.quantity_of(game::wood.keyid) == 1,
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

void merged_combat_direction()
{
    using namespace lc1;
    TestSaveSlot slot{game::sword.keyid};
    for (bool guard : {false, true}) {
        SimulationSettings settings;
        settings.world.tick_rate = 15;
        settings.world.time_scale = .01F;
        GameSimulation simulation{Save{slot.directory()}, dialog_catalog, fixtures, settings};
        PlayerId const id{1};
        auto connection = simulation.connect(id);
        PlayerControls input{
            .view = {.look_delta = {20, 0}, .mouse_enabled = true, .mode = ViewMode::FirstPerson}};
        auto const before = connection.submit(input);
        input.secondary_pressed = input.secondary_held = guard;
        input.swing_weapon = input.hold_attack = !guard;
        input.view.look_delta = {.5F, 0};
        connection.submit(input);
        input.swing_weapon = input.secondary_pressed = false;
        input.view.look_delta = {-6, 0};
        connection.submit(input);
        input.view.look_delta = {10, 0};
        auto const after = connection.submit(input);
        check(before.tick == after.tick, "all four input frames precede one simulation tick");
        simulation.set_time_rate(1);
        auto const state = wait_for(simulation, [&](auto const &s) {
            return s.players.at(id).input_sequence == after.sequence;
        });
        auto const &actor = state->player(id);
        check(guard ? actor.guard == GuardDirection::Left
                    : actor.preparing_attack && actor.attack_direction == AttackDirection::Left,
              "only the first deliberate motion during the press selects the direction");
        check(std::abs(actor.pose.body_yaw() +
                       24.5F * PlayerCharacterController::look_sensitivity) < .0001F,
              "camera yaw still includes motion before and after the direction was selected");
    }
}

void guard_input()
{
    using namespace lc1;
    TestSaveSlot slot{game::sword.keyid};
    GameServer server{slot.directory(), dialog_catalog, fixtures};
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    auto const id = client.player_id();
    select_character(client, {1});
    auto guard = [&](glm::vec2 delta, bool pressed, bool held,
                     std::optional<GuardDirection> expected) {
        auto const seq =
            client.send({.controls = {.view = {.look_delta = delta, .mouse_enabled = true},
                                      .secondary_pressed = pressed,
                                      .secondary_held = held}});
        auto const state = wait_frame(client, [&](auto const &s) {
            auto const &p = s.players.at(id);
            return p.input_sequence == seq && s.tick > p.input_tick;
        });
        check(state.player(id).guard == expected && !state.player(id).attack_sequence,
              "the server preserves the selected guard until release without swinging");
    };
    guard({-6, 1}, true, true, GuardDirection::Left);
    guard({8, 1}, false, true, GuardDirection::Left);
    guard({}, false, false, std::nullopt);
    guard({8, 1}, true, true, GuardDirection::Right);
}

void failure_and_shutdown()
{
    TestSaveSlot slot{lc1::game::sword.keyid};
    {
        lc1::GameServer server{slot.directory(), dialog_catalog, fixtures};
        auto &simulation = server.simulation();
        lc1::GameClient client{server.endpoint(), fixtures, dialog_catalog};
        select_character(client, {1});
        auto connection = simulation.connect(client.player_id());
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
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
            while (std::chrono::steady_clock::now() < deadline) {
                client.presentation_snapshot();
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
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
