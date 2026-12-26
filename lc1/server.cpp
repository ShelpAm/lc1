#include "config.hpp"
#include "lc1/game/session/game-server.hpp"
#include "lc1/game/session/save.hpp"
#include "lc1/utf8-path.hpp"
#include "main.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <thread>

namespace lc1::app {
namespace {
struct ServerFile {
    std::string dialog_root;
    std::string save_root;
    std::string default_save;
};

} // namespace

void run(int argc, char const *const *argv, std::function<bool()> const &stop_requested)
{
    if (argc != 3 || std::string_view{argv[1]} != "--listen")
        throw Error("expected --listen IP:PORT");
    auto const listen = Endpoint::parse(argv[2]);
    std::filesystem::path const root = "runtime/server";
    auto const config = read_yaml<ServerFile>(root / "config.yaml");
    if (config.dialog_root.empty() || config.save_root.empty())
        throw Error("runtime/server/config.yaml: dialog_root and save_root must not be empty");
    GameServer server{Save::slot_directory(path_from_utf8(config.save_root), config.default_save),
                      path_from_utf8(config.dialog_root) / "catalog.yaml", root,
                      SimulationSettings::load(root), listen};
    // Signal the local launcher only after this process owns the listening socket.
    if (auto const *ready = std::getenv("LC1_READY_FILE"); ready && *ready) {
        if (!std::ofstream{path_from_utf8(ready), std::ios::app})
            throw Error("cannot signal server readiness at {}", ready);
    }
    while (!stop_requested()) {
        server.simulation().snapshot(); // Propagate a worker failure even with no clients.
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
}

} // namespace lc1::app
