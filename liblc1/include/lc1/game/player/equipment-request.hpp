#pragma once

#include "lc1/game/character/character-id.hpp"

#include <cstdint>

namespace lc1 {

struct EquipmentRequest {
    CharacterId character;
    std::uint32_t resource;
    bool equip = true;
    enum class Supply { None, Fletch, Transfer };
    Supply supply = Supply::None;
};

} // namespace lc1
