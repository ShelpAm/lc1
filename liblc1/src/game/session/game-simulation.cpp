#include "lc1/game/session/game-simulation.hpp"
#include "lc1/error.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace lc1 {
GameSimulation::GameSimulation(Save const &save, std::filesystem::path const &dialog_catalog,
                               std::filesystem::path const &server_root,
                               SimulationSettings settings)
    : clock_(settings.world), world_(save, dialog_catalog, server_root, {}, settings),
      time_rate_(clock_.time_scale),
      snapshot_(std::make_shared<WorldSnapshot const>(world_.initial_snapshot(time_rate_))),
      previous_snapshot_(snapshot_)
{
    for (auto const &[id, _] : world_.players())
        inputs_.emplace(id, PlayerInput{});
    next_tick_ = std::chrono::steady_clock::now() +
                 std::chrono::duration<double>{1.0 / (clock_.tick_rate * time_rate_)};
    presentation_end_ = next_tick_;
    thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
    spdlog::info("[simulation] started tick_rate={} players={}", clock_.tick_rate,
                 world_.players().size());
}

void GameSimulation::set_time_rate(float rate)
{
    {
        std::scoped_lock lock{mutex_};
        // Keep a partially elapsed step. An overloaded fast-forward must not keep
        // running at full speed after the user returns to normal speed.
        Deadline const now = std::chrono::steady_clock::now();
        auto const rescale = [&](Deadline end) {
            return now + (std::max(end, now) - now) * (static_cast<double>(time_rate_) / rate);
        };
        next_tick_ = rescale(next_tick_);
        presentation_end_ = rescale(presentation_end_);
        time_rate_ = rate;
    }
    wake_.notify_one();
}

void GameSimulation::edit_terrain(TerrainEdit edit)
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    terrain_edits_.push_back(edit);
}

GameSimulation::~GameSimulation()
{
    thread_.request_stop();
    wake_.notify_all();
    thread_.join();
    spdlog::info("[simulation] stopped tick={} failed={}", tick_, static_cast<bool>(failure_));
}

GameSimulation::Connection::Connection(GameSimulation &simulation, PlayerId id)
    : simulation_(&simulation), id_(id)
{
}

std::uint64_t GameSimulation::Connection::send(ClientInput input) const
{
    return submit(std::move(input.controls), input.equipment, input.drop).sequence;
}

InputStamp GameSimulation::Connection::submit(PlayerControls input,
                                              std::optional<EquipmentRequest> equipment,
                                              std::optional<DropRequest> drop) const
{
    return simulation_->submit(id_, std::move(input), equipment, drop);
}

void GameSimulation::Connection::transfer_control(CharacterId target) const
{
    simulation_->transfer_control(id_, target);
}

void GameSimulation::transfer_control(PlayerId id, CharacterId target)
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    transfer_requests_.insert_or_assign(id, target);
    inputs_.at(id).pending = PlayerControls{};
}

PlayerId GameSimulation::Connection::player_id() const
{
    return id_;
}

GameSimulation::Connection GameSimulation::connect(PlayerId id)
{
    // Player IDs are fixed; control transfers change only their character bindings.
    if (!inputs_.contains(id))
        throw Error("unknown player {}", id.value);
    return Connection{*this, id};
}

InputStamp GameSimulation::submit(PlayerId id, PlayerControls input,
                                  std::optional<EquipmentRequest> equipment,
                                  std::optional<DropRequest> drop)
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    auto &slot = inputs_.at(id);
    // Several render frames may arrive before the next tick. Keep the newest held state,
    // accumulate mouse motion, and retain edges across a subsequent release/UI-gated frame.
    if (slot.pending) {
        auto const &previous = *slot.pending;
        input.toggle_debug_flight ^= previous.toggle_debug_flight;
        input.toggle_prone ^= previous.toggle_prone;
        input.jump |= previous.jump;
        if (!input.cancel_attack) {
            input.swing_weapon |= previous.swing_weapon;
            input.fill_soil |= previous.fill_soil;
            input.release_attack |= previous.release_attack;
        }
        if (input.build && previous.build && input.build->action == BuildAction::None &&
            previous.build->action != BuildAction::None) {
            bool const held = input.build->hammer;
            input.build = previous.build;
            input.build->hammer = held;
        }
        input.nod |= previous.nod;
        input.interact |= previous.interact;
        input.formation_orders.insert(input.formation_orders.begin(),
                                      previous.formation_orders.begin(),
                                      previous.formation_orders.end());
        if (!input.social)
            input.social = previous.social;
        if (!input.proportions)
            input.proportions = previous.proportions;
        if (input.response_index < 0)
            input.response_index = previous.response_index;
        if (!input.view.view_changed) {
            input.view.look_delta += previous.view.look_delta;
            input.view.view_changed = previous.view.view_changed;
            input.view.restored_first_person_angles = previous.view.restored_first_person_angles;
        }
    }
    if (equipment)
        equipment_requests_.emplace(id, *equipment);
    if (drop)
        drop_requests_.emplace(id, *drop);
    slot.pending = std::move(input);
    slot.pending_stamp = {.sequence = ++slot.sequence, .tick = tick_ + 1};
    return slot.pending_stamp;
}

std::shared_ptr<WorldSnapshot const> GameSimulation::snapshot() const
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    return snapshot_;
}

WorldSnapshot GameSimulation::Connection::presentation_snapshot() const
{
    auto const &host = *simulation_;
    std::shared_ptr<WorldSnapshot const> previous;
    std::shared_ptr<WorldSnapshot const> current;
    float alpha;
    float rate;
    {
        std::lock_guard lock{host.mutex_};
        if (host.failure_)
            std::rethrow_exception(host.failure_);
        previous = host.previous_snapshot_;
        rate = host.time_rate_;
        current = host.snapshot_;
        std::chrono::duration<double> const remaining =
            host.presentation_end_ - std::chrono::steady_clock::now();
        alpha = static_cast<float>(
            std::clamp(1.0 - remaining.count() * host.clock_.tick_rate * rate, 0.0, 1.0));
    }
    auto frame = interpolate_world(*previous, *current, alpha);
    // Occupied characters remain visible for control, formation and equipment eligibility.
    for (auto &[id, player] : frame.players)
        if (id != id_)
            player = PlayerSnapshot{.character_id = player.character_id};
    // A rate change applies to the pending interval, even before the next tick.
    frame.time_rate = rate;
    return frame;
}

std::future<SerializedWorld> GameSimulation::save_data()
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    std::promise<SerializedWorld> request;
    auto result = request.get_future();
    save_requests_.push_back(std::move(request));
    return result;
}

Continent const &GameSimulation::continent() const
{
    return world_.continent();
}

DialogCatalog const &GameSimulation::dialog_catalog() const
{
    return world_.dialogs().catalog();
}

void GameSimulation::run(std::stop_token stop)
{
    std::vector<std::promise<SerializedWorld>> requests;
    try {
        std::map<PlayerId, PlayerControls> controls;
        std::multimap<PlayerId, EquipmentRequest> equipment;
        std::multimap<PlayerId, DropRequest> drops;
        std::vector<TerrainEdit> edits;
        std::map<PlayerId, CharacterId> transfers;
        std::optional<Deadline> last_warning;
        double calendar_origin = world_.local_hour();
        while (!stop.stop_requested()) {
            std::uint64_t tick;
            float rate;
            {
                std::unique_lock lock{mutex_};
                while (!stop.stop_requested() && std::chrono::steady_clock::now() < next_tick_) {
                    auto const deadline = next_tick_;
                    wake_.wait_until(lock, stop, deadline, [&] { return next_tick_ != deadline; });
                }
                if (stop.stop_requested())
                    break;
                tick = ++tick_;
                rate = time_rate_;
                controls.clear();
                for (auto &[id, slot] : inputs_) {
                    if (slot.pending) {
                        controls.emplace(id, std::move(*slot.pending));
                        slot.applied = slot.pending_stamp;
                        slot.pending.reset();
                    }
                }
                requests.swap(save_requests_);
                edits.clear();
                edits.swap(terrain_edits_);
                equipment.swap(equipment_requests_);
                drops.swap(drop_requests_);
                transfers.clear();
                transfers.swap(transfer_requests_);
            }
            Deadline const started = std::chrono::steady_clock::now();
            for (auto const &[id, target] : transfers)
                world_.transfer_control(id, target);
            for (auto const &edit : edits)
                world_.edit_terrain(edit);
            auto const seconds = double(tick) / clock_.tick_rate;
            double const hour = calendar_origin + seconds / clock_.seconds_per_hour;
            world_.set_local_hour(hour);
            world_.update(1.F / clock_.tick_rate, controls, equipment, drops);
            // Keep ordinary ticks exact. Only a guest's rest advances the calendar further.
            calendar_origin += world_.local_hour() - hour;
            equipment.clear();
            drops.clear();
            Deadline const simulated = std::chrono::steady_clock::now();
            auto state = capture_world(world_, rate, snapshot_.get());
            Deadline const captured = std::chrono::steady_clock::now();
            state.tick = tick;
            state.simulation_seconds = seconds;
            for (auto const &[id, slot] : inputs_) {
                auto &player = state.players.at(id);
                player.input_sequence = slot.applied.sequence;
                player.input_tick = slot.applied.tick;
            }
            auto published = std::make_shared<WorldSnapshot const>(std::move(state));
            Deadline deadline;
            std::shared_ptr<WorldSnapshot const> retired;
            std::chrono::duration<double> interval;
            {
                std::lock_guard lock{mutex_};
                retired = std::move(previous_snapshot_);
                previous_snapshot_ = std::move(snapshot_);
                snapshot_ = std::move(published);
                // Advance from the planned deadline, never from completion time.
                interval = std::chrono::duration<double>{1.0 / (clock_.tick_rate * time_rate_)};
                next_tick_ += interval;
                // The renderer cannot start blending until both snapshots are available.
                presentation_end_ = std::chrono::steady_clock::now() + interval;
                deadline = next_tick_;
            }
            // Destruction may release an entire roster. Never hold up a reader
            // or stamp new input behind it.
            retired.reset();
            Deadline const now = std::chrono::steady_clock::now();
            auto const lag = now - deadline;
            if (lag >= interval &&
                (!last_warning || now - *last_warning >= std::chrono::seconds{1})) {
                spdlog::warn(
                    "[simulation] behind tick={} lag_ms={:.1f} update_ms={:.1f} budget_ms={:.1f} "
                    "world_ms={:.1f} capture_ms={:.1f} publish_ms={:.1f}",
                    tick, lag.count() * 1000, (now - started).count() * 1000,
                    interval.count() * 1000, (simulated - started).count() * 1000,
                    (captured - simulated).count() * 1000, (now - captured).count() * 1000);
                last_warning = now;
            }
            else if (last_warning && now < deadline) {
                spdlog::info("[simulation] caught up tick={}", tick);
                last_warning.reset();
            }
            if (!requests.empty()) {
                auto const saved = world_.snapshot();
                for (auto &request : requests)
                    request.set_value(saved);
                spdlog::debug("[simulation] save snapshot tick={} requests={} characters={}", tick,
                              requests.size(), saved.characters.size());
                requests.clear();
            }
        }
    }
    catch (...) {
        auto const failure = std::current_exception();
        std::lock_guard lock{mutex_};
        failure_ = failure;
        for (auto &request : requests)
            request.set_exception(failure);
        for (auto &request : save_requests_)
            request.set_exception(failure);
        save_requests_.clear();
    }
}
} // namespace lc1
