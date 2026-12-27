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
                               SimulationSettings settings, std::function<void()> on_change)
    : clock_(settings.world), world_(save, dialog_catalog, server_root, {}, settings),
      time_rate_(clock_.time_scale),
      snapshot_(std::make_shared<WorldSnapshot const>(world_.initial_snapshot(time_rate_))),
      on_change_(std::move(on_change))
{
    for (auto const &[id, _] : world_.players())
        inputs_.emplace(id, PlayerInput{});
    next_tick_ = std::chrono::steady_clock::now() +
                 std::chrono::duration<double>{1.0 / (clock_.tick_rate * time_rate_)};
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
        time_rate_ = rate;
    }
    wake_.notify_one();
    if (on_change_)
        on_change_();
}

float GameSimulation::time_rate() const
{
    std::scoped_lock lock{mutex_};
    return time_rate_;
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

std::uint64_t GameSimulation::Connection::send(CharacterId character, ClientInput input) const
{
    return simulation_->submit(id_, character, std::move(input)).sequence;
}

InputStamp GameSimulation::Connection::submit(PlayerControls input,
                                              std::optional<EquipmentRequest> equipment,
                                              std::optional<DropRequest> drop) const
{
    return simulation_->submit(id_, std::nullopt, {std::move(input), equipment, drop});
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
}

PlayerId GameSimulation::Connection::player_id() const
{
    return id_;
}

GameSimulation::Connection GameSimulation::connect(PlayerId id)
{
    std::scoped_lock lock{mutex_};
    if (!inputs_.contains(id))
        throw Error("unknown player {}", id.value);
    return Connection{*this, id};
}

InputStamp GameSimulation::submit(PlayerId id, std::optional<CharacterId> character,
                                  ClientInput input)
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    auto const player = snapshot_->players.find(id);
    if (player == snapshot_->players.end())
        throw Error("select a character before sending input");
    auto const source = character.value_or(player->second.character_id);
    auto &slot = inputs_.at(id);
    if (slot.pending && slot.pending->character == source)
        input.controls.merge_previous(slot.pending->controls);
    else
        slot.pending.emplace(PendingInput{source});
    auto &pending = *slot.pending;
    pending.controls = std::move(input.controls);
    if (input.equipment)
        pending.equipment.push_back(*input.equipment);
    if (input.drop)
        pending.drops.push_back(*input.drop);
    return {.sequence = ++slot.sequence, .tick = tick_ + 1};
}

std::shared_ptr<WorldSnapshot const> GameSimulation::snapshot() const
{
    std::scoped_lock lock{mutex_};
    if (failure_)
        std::rethrow_exception(failure_);
    return snapshot_;
}

GameSimulation::Connection GameSimulation::connect()
{
    std::scoped_lock lock{mutex_};
    while (inputs_.contains(PlayerId{next_player_}))
        ++next_player_;
    PlayerId id{next_player_++};
    inputs_.try_emplace(id);
    return Connection{*this, id};
}

void GameSimulation::Connection::disconnect() const
{
    std::scoped_lock lock{simulation_->mutex_};
    simulation_->departures_.push_back(id_);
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
        std::vector<std::pair<PlayerId, PendingInput>> batch;
        std::map<PlayerId, PlayerControls> controls;
        std::multimap<PlayerId, EquipmentRequest> equipment;
        std::multimap<PlayerId, DropRequest> drops;
        std::vector<TerrainEdit> edits;
        std::map<PlayerId, CharacterId> transfers;
        std::vector<PlayerId> departures;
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
                batch.clear();
                departures.clear();
                departures.swap(departures_);
                for (auto id : departures) {
                    inputs_.erase(id);
                    transfer_requests_.erase(id);
                }
                for (auto &[id, slot] : inputs_) {
                    if (slot.pending) {
                        batch.emplace_back(id, std::move(*slot.pending));
                        slot.applied = {.sequence = slot.sequence, .tick = tick};
                        slot.pending.reset();
                    }
                }
                requests.swap(save_requests_);
                edits.clear();
                edits.swap(terrain_edits_);
                transfers.clear();
                transfers.swap(transfer_requests_);
            }
            Deadline const started = std::chrono::steady_clock::now();
            for (auto id : departures)
                world_.release_control(id);
            for (auto const &[id, target] : transfers)
                world_.transfer_control(id, target);
            // Acknowledge every consumed sequence, but apply only the input sampled
            // for the binding that survived this tick's transfers.
            controls.clear();
            for (auto &[id, input] : batch) {
                if (world_.player(id).id() != input.character)
                    continue;
                controls.emplace(id, std::move(input.controls));
                for (auto const &request : input.equipment)
                    equipment.emplace(id, request);
                for (auto const &request : input.drops)
                    drops.emplace(id, request);
            }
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
            {
                std::scoped_lock lock{mutex_};
                for (auto &[id, player] : state.players) {
                    auto const &applied = inputs_.at(id).applied;
                    player.input_sequence = applied.sequence;
                    player.input_tick = applied.tick;
                }
            }
            auto published = std::make_shared<WorldSnapshot const>(std::move(state));
            Deadline deadline;
            std::shared_ptr<WorldSnapshot const> retired;
            std::chrono::duration<double> interval;
            {
                std::lock_guard lock{mutex_};
                retired = std::move(snapshot_);
                snapshot_ = std::move(published);
                // Advance from the planned deadline, never from completion time.
                interval = std::chrono::duration<double>{1.0 / (clock_.tick_rate * time_rate_)};
                next_tick_ += interval;
                deadline = next_tick_;
            }
            if (on_change_)
                on_change_();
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
        if (on_change_)
            on_change_();
    }
}
} // namespace lc1
