#pragma once

#include "capture.hpp"
#include "lc1/game/session/save.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <chrono>
#include <thread>

namespace tests::pbr {

// The world and its snapshot must outlive the presentation.
inline lc1::GameWorld load_world()
{
    return lc1::GameWorld{
        lc1::Save{"runtime/server/saves/01", std::vector<lc1::SerializedPlayer>{{1, 1}}},
        "runtime/server/dialogs/catalog.yaml", "runtime/server"};
}

inline lc1::WorldPresentation make_presentation(lc1::Device const &device,
                                                lc1::GameWorld const &world,
                                                lc1::WorldSnapshot const &state,
                                                lc1::OutputSettings output, lc1::PlayerId observer)
{
    return lc1::WorldPresentation{device,
                                  "runtime/client/assets",
                                  "runtime/client/presentation",
                                  world.continent(),
                                  state,
                                  output,
                                  observer,
                                  world.dialogs().catalog()};
}

inline void settle_world(lc1::WorldPresentation &presentation)
{
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!presentation.update(0, {})) {
        check(std::chrono::steady_clock::now() < deadline, "world streaming did not settle");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

inline void check_weapon_mount(lc1::scene::Model const &weapon, lc1::scene::Model const &character,
                               std::size_t mount)
{
    auto const hand = character.node_world_matrix(mount)[3];
    auto const rotation = glm::mat3{character.state.world_transform} *
                          glm::mat3_cast(character.state.node_rotation(mount));
    for (int axis = 0; axis < 3; ++axis) {
        near(weapon.state.world_transform[3][axis], hand[axis], "weapon follows hand position");
        near(glm::length(glm::vec3{weapon.state.world_transform[axis]}), 1,
             "mount preserves weapon size");
        for (int row = 0; row < 3; ++row)
            near(weapon.state.world_transform[axis][row], rotation[axis][row],
                 "weapon follows hand rotation");
    }
}
} // namespace tests::pbr
