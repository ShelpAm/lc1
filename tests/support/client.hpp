#pragma once

#include "lc1/error.hpp"
#include "lc1/game/session/game-client.hpp"
#include <chrono>
#include <thread>

namespace tests {
template <class Predicate>
lc1::WorldSnapshot wait_frame(lc1::GameClient const &client, Predicate predicate)
{
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    do {
        auto state = client.presentation_snapshot();
        if (predicate(state))
            return state;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    } while (std::chrono::steady_clock::now() < deadline);
    throw lc1::Error("client did not receive the expected state within five seconds");
}

inline lc1::WorldSnapshot select_character(lc1::GameClient &client, lc1::CharacterId id)
{
    client.transfer_control(id);
    return wait_frame(client, [&](auto const &frame) {
        auto binding = frame.players.find(client.player_id());
        return binding != frame.players.end() && binding->second.character_id == id;
    });
}
} // namespace tests
