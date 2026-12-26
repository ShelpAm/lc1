#pragma once

#include "lc1/game/player/drop-request.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <filesystem>
#include <memory>

namespace lc1 {
class DialogCatalog;

struct Endpoint {
    std::string address = "127.0.0.1";
    std::uint16_t port = 0;
    static Endpoint parse(std::string_view text);
};

struct ClientInput {
    PlayerControls controls{};
    std::optional<EquipmentRequest> equipment{};
    std::optional<DropRequest> drop{};
};

// Each TCP connection gets its own PlayerId. Request a character before sending input.
// Input and presentation are main-thread operations. Construction waits for the first snapshot.
class GameClient {
  public:
    GameClient(Endpoint const &endpoint, std::filesystem::path const &content_root,
               std::filesystem::path const &dialog_catalog);
    ~GameClient();
    GameClient(GameClient &&) noexcept;
    GameClient(GameClient const &) = delete;
    GameClient &operator=(GameClient const &) = delete;
    PlayerId player_id() const;
    Continent const &continent() const;
    DialogCatalog const &dialog_catalog() const;
    WorldSnapshot presentation_snapshot() const;
    // The applied tick arrives in the player's snapshot.
    std::uint64_t send(ClientInput input);
    void transfer_control(CharacterId target);
    // Includes TCP message framing, excludes handshake and lower-layer headers.
    std::uint64_t received_bytes() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace lc1
