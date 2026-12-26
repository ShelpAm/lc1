#pragma once

#include "lc1/game/session/game-client.hpp"
#include "lc1/game/world/game-world.hpp"

#include <chrono>
#include <condition_variable>
#include <exception>
#include <future>
#include <mutex>
#include <thread>

namespace lc1 {
struct InputStamp {
    std::uint64_t sequence;
    std::uint64_t tick; // Earliest simulation tick that can consume this input.
};

// Owns the world and its fixed-rate worker. Main-thread access uses value messages only,
// except for the immutable continent and dialog catalog, which outlive the joined worker.
class GameSimulation {
  public:
    explicit GameSimulation(Save const &save, std::filesystem::path const &dialog_catalog,
                            std::filesystem::path const &server_root,
                            SimulationSettings settings = {});

    GameSimulation(GameSimulation const &) = delete;
    GameSimulation &operator=(GameSimulation const &) = delete;
    GameSimulation(GameSimulation &&) = delete;
    GameSimulation &operator=(GameSimulation &&) = delete;

    ~GameSimulation();

    class Connection final : public GameClient {
      public:
        std::uint64_t send(ClientInput input) const override;
        // Local callers can also inspect the fixed-step scheduler's input stamp.
        InputStamp submit(PlayerControls input, std::optional<EquipmentRequest> equipment = {},
                          std::optional<DropRequest> drop = {}) const;
        void transfer_control(CharacterId target) const override;
        PlayerId player_id() const override;
        WorldSnapshot presentation_snapshot() const override;

      private:
        friend class GameSimulation;
        Connection(GameSimulation &simulation, PlayerId id);
        GameSimulation *simulation_; // Non-null; simulation outlives the bound handle.
        PlayerId id_;
    };

    // Bind an already identified player. No authentication or network transport here.
    Connection connect(PlayerId id);
    // Host diagnostics and checkpoints see every player, without interpolation.
    std::shared_ptr<WorldSnapshot const> snapshot() const;
    std::future<SerializedWorld> save_data();
    void edit_terrain(TerrainEdit edit);
    void set_time_rate(float rate);
    Continent const &continent() const;

    DialogCatalog const &dialog_catalog() const;

  private:
    InputStamp submit(PlayerId id, PlayerControls input, std::optional<EquipmentRequest> equipment,
                      std::optional<DropRequest> drop);
    void transfer_control(PlayerId id, CharacterId target);
    void run(std::stop_token stop);

    struct PlayerInput {
        std::optional<PlayerControls> pending;
        InputStamp pending_stamp{};
        InputStamp applied{};
        std::uint64_t sequence = 0;
    };

    WorldSettings const clock_;
    GameWorld world_;
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<PlayerId, PlayerInput> inputs_;
    std::multimap<PlayerId, EquipmentRequest> equipment_requests_;
    std::multimap<PlayerId, DropRequest> drop_requests_;
    std::map<PlayerId, CharacterId> transfer_requests_;
    std::uint64_t tick_ = 0;
    float time_rate_ = 1;
    std::vector<TerrainEdit> terrain_edits_;
    std::vector<std::promise<SerializedWorld>> save_requests_;
    std::shared_ptr<WorldSnapshot const> snapshot_;
    std::shared_ptr<WorldSnapshot const> previous_snapshot_;
    using Deadline =
        std::chrono::time_point<std::chrono::steady_clock, std::chrono::duration<double>>;
    Deadline next_tick_{};
    Deadline presentation_end_{};
    std::exception_ptr failure_;
    // Last: all state is initialized before the worker starts, and joined before teardown.
    std::jthread thread_;
};
} // namespace lc1
