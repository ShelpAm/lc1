#include "lc1/game/session/game-simulation.hpp"
#include "lc1/error.hpp"
#include "lc1/game/resources/catalog.hpp"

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

namespace {
void check(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string{message});
}

class TestSaveSlot {
  public:
    TestSaveSlot()
        : directory(std::filesystem::temp_directory_path() /
                    std::format("lc1-simulation-test-{:p}", static_cast<void const *>(this)))
    {
        auto data = lc1::Save{"saves/01"}.data();
        std::ranges::sort(data.characters, {}, &lc1::SerializedCharacter::keyid);
        for (std::size_t index = 0; index < data.characters.size(); ++index) {
            auto &character = data.characters[index];
            character.x = static_cast<float>(index) * 10.0F;
            character.y = 0;
            character.z = 64;
            character.body_yaw = 0;
            character.look_yaw = 0;
            character.look_pitch = 0;
            character.patrol = false;
            character.bag.clear();
        }
        for (auto &state : data.characters)
            if (state.keyid == 100025) {
                state.x = 0;
                state.z = 62;
            }
        for (auto &character : data.characters)
            if (character.keyid == data.session.players.front().character)
                character.main_hand = 1001;
        lc1::Save::write(directory, data);
    }

    ~TestSaveSlot() { std::filesystem::remove_all(directory); }

    std::filesystem::path directory;
};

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

void presentation_interpolation()
{
    lc1::GameWorld world{lc1::Save{"saves/01"}, "dialogs/catalog.yaml"};
    auto previous = lc1::capture_world(world);
    for (auto &character : previous.characters) {
        character.pose.world_transform.position = {0, 0, 0};
        character.pose.world_transform.rotation.y = 179;
        character.pose.relative_look_yaw = -20;
        character.pose.relative_look_pitch = -10;
    }
    auto current = previous;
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

void fixed_rate_and_messages()
{
    TestSaveSlot slot;
    lc1::Save save{slot.directory};
    lc1::GameSimulation simulation{save, "dialogs/catalog.yaml"};
    auto connection = simulation.connect(lc1::PlayerId{1});
    auto const initial = simulation.snapshot();
    auto const initial_position = initial->player(lc1::PlayerId{1}).pose.position();
    lc1::PlayerControls input;
    input.view.keyboard_enabled = true;
    input.movement = {0, 1};
    auto const started = connection.submit(input);
    // No render update or further input is needed for simulation progress.
    auto const moving =
        wait_for(simulation, [&](auto const &state) { return state.tick >= started.tick + 8; });
    check(moving->players.at(lc1::PlayerId{1}).input_sequence == started.sequence &&
              moving->players.at(lc1::PlayerId{1}).input_tick == started.tick,
          "published state acknowledges the input sequence and its simulation tick");
    lc1::GameWorld reference{save, "dialogs/catalog.yaml"};
    lc1::PlayerControls controls;
    lc1::PlayerCharacterController player_controller{controls};
    reference.player(lc1::PlayerId{1}).set_controller(&player_controller);
    for (std::uint64_t tick = 1; tick <= moving->tick; ++tick) {
        if (tick == started.tick)
            controls = input;
        reference.update(lc1::GameSimulation::step_seconds, {});
    }
    check(glm::distance(reference.player(lc1::PlayerId{1}).position(),
                        moving->player(lc1::PlayerId{1}).pose.position()) < 0.0001F,
          "worker state equals the same number of fixed simulation steps without rendering");
    check(initial->player(lc1::PlayerId{1}).pose.position() == initial_position,
          "previously acquired snapshots remain immutable while the worker advances");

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

void one_shot_inputs()
{
    TestSaveSlot slot;
    lc1::GameSimulation simulation{lc1::Save{slot.directory}, "dialogs/catalog.yaml"};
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
    TestSaveSlot slot;
    auto data = lc1::Save{slot.directory}.data();
    data.session.players = {{17, 1}, {29, 100024}};
    lc1::Save::write(slot.directory, data);
    lc1::GameSimulation simulation{lc1::Save{slot.directory}, "dialogs/catalog.yaml"};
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

void control_transfer_requests_are_consumed_once()
{
    TestSaveSlot checkpoint;
    lc1::GameSimulation simulation{lc1::Save{checkpoint.directory}, "dialogs/catalog.yaml"};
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
    TestSaveSlot slot;
    auto data = Save{slot.directory}.data();
    auto const id = data.session.players.front().character;
    for (auto &character : data.characters)
        if (character.keyid == id) {
            character.main_hand = 0;
            character.equipment.erase(EquipmentType::Head);
        }
    for (auto &state : data.characters)
        if (state.keyid == id)
            state.bag = {{game::flashlight.keyid, 1}, {game::iron_helmet.keyid, 1}};
    Save::write(slot.directory, data);
    GameSimulation simulation{Save{slot.directory}, "dialogs/catalog.yaml"};
    auto connection = simulation.connect(PlayerId{1});
    auto const before = simulation.snapshot();
    connection.submit({}, EquipmentRequest{CharacterId{id}, game::iron_helmet.keyid, true});
    connection.submit({}, EquipmentRequest{CharacterId{id}, game::flashlight.keyid, true});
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
    auto const save_data = simulation.save_data().get();
    auto const saved_player =
        std::ranges::find(save_data.characters, id, &SerializedCharacter::keyid);
    check(saved_player != save_data.characters.end() && saved_player->flashlight_on.value(),
          "worker save includes flashlight switch state");
}

void failure_and_shutdown()
{
    TestSaveSlot slot;
    {
        lc1::GameSimulation simulation{lc1::Save{slot.directory}, "dialogs/catalog.yaml"};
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
    }
    // Exercise cancellation both while sleeping and immediately after construction.
    for (int i = 0; i < 5; ++i) {
        lc1::GameSimulation simulation{lc1::Save{slot.directory}, "dialogs/catalog.yaml"};
    }
}
} // namespace

int main()
{
    try {
        presentation_interpolation();
        control_transfer_requests_are_consumed_once();
        fixed_rate_and_messages();
        one_shot_inputs();
        independent_players();
        equipment_and_tool_messages();
        failure_and_shutdown();
        std::cout << "game simulation tests passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
