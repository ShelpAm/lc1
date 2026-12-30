#pragma once

#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include <chrono>
#include <deque>

namespace lc1 {
class Continent;

// Main thread only. Reconstruct the observer's motion from a completed server tick.
class PlayerPrediction {
  public:
    using Clock = std::chrono::steady_clock;
    void submit(std::uint64_t sequence, PlayerControls const &controls, Clock::time_point sent);
    void apply(Continent const &continent, PlayerId player, WorldSnapshot const &server,
               WorldSnapshot &frame, std::uint32_t tick_rate, Clock::time_point received,
               Clock::time_point now);

  private:
    struct Input {
        std::uint64_t sequence{};
        Clock::time_point sent{};
        PlayerCharacterInput view{};
        glm::vec2 movement{};
        Gait gait{};
        bool jump{};
        float vertical{}, flight_speed{};
    };

    struct Base {
        CharacterId character;
        std::uint64_t tick;
        Clock::time_point tick_time, received;
        CharacterPose pose;
        PlayerMotion motion;
        float rate;
    };

    std::optional<Base> base_;
    std::deque<Input> pending_;
    Input held_;
    glm::vec3 correction_{};
};
} // namespace lc1
