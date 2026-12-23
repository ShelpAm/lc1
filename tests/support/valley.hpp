#pragma once
#include "../../liblc1/src/game/continent/layout.hpp"
#include "fixtures.hpp"
#include "lc1/game/continent/continent.hpp"

namespace tests {
inline lc1::Continent valley_fixture()
{
    auto data = lc1::read_layout(fixtures / "valley.yaml",
                                 std::vector(64, std::vector(64, lc1::TileData{})));
    lc1::add_starter_buildings(data);
    lc1::add_mill_walk(data);
    return lc1::Continent{std::move(data)};
}
} // namespace tests
