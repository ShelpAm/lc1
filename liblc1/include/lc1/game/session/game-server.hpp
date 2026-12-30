#pragma once

#include "lc1/game/session/game-simulation.hpp"

namespace lc1 {
// Owns the authoritative simulation and TCP listener. The default endpoint
// allocates an ephemeral loopback port for tests and benchmarks.
class GameServer {
  public:
    GameServer(std::filesystem::path const &directory, std::filesystem::path const &dialog_catalog,
               std::filesystem::path const &server_root, SimulationSettings settings = {},
               Endpoint const &listen = {});
    ~GameServer();
    GameServer(GameServer const &) = delete;
    GameServer &operator=(GameServer const &) = delete;
    Endpoint endpoint() const;
    GameSimulation &simulation();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace lc1
