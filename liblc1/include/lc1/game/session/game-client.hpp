#pragma once

#include "lc1/game/player/drop-request.hpp"
#include "lc1/game/player/equipment-request.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace lc1 {
struct ClientInput {
    PlayerControls controls{};
    std::optional<EquipmentRequest> equipment{};
    std::optional<DropRequest> drop{};
};

// One bound player. Only the published PlayerSnapshot confirms consumption.
class GameClient {
  public:
    virtual ~GameClient() = default;
    virtual PlayerId player_id() const = 0;
    virtual WorldSnapshot presentation_snapshot() const = 0;
    // Return the sequence immediately. The applied tick arrives in the player's snapshot.
    virtual std::uint64_t send(ClientInput input) const = 0;
    virtual void transfer_control(CharacterId target) const = 0;
};
} // namespace lc1
