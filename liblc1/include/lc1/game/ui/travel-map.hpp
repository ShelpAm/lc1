#pragma once

#include "lc1/game/continent/continent.hpp"
#include <optional>
#include <span>
#include <vector>

namespace lc1 {
struct Translations;

// Local UI state only. An unset focus follows the current player's ground position.
class TravelMap {
  public:
    bool open() const;
    bool regional() const;
    std::span<glm::vec2 const> pins() const;
    void toggle();
    void switch_view();
    void recenter();
    void draw(Continent const &continent, glm::vec2 player, Translations const &text);

  private:
    bool open_ = false;
    bool regional_ = false;
    std::optional<glm::vec2> focus_;
    float zoom_ = 1;
    std::vector<glm::vec2> pins_;
    // Contiguous wet tiles in each row of the session's immutable continent.
    std::optional<std::vector<GroundBounds>> waterways_;
};
} // namespace lc1
