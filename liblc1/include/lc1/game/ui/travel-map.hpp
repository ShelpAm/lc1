#pragma once

#include "lc1/game/continent/continent.hpp"
#include <optional>
#include <span>
#include <vector>

namespace lc1 {
struct Translations;

struct PinIndicator {
    glm::vec2 center;
    glm::vec2 direction;
    float distance;
};

// Heading is the camera's horizontal unit vector in world XZ. Results follow pin order.
std::vector<PinIndicator> pin_indicators(std::span<glm::vec2 const> pins, glm::vec2 player,
                                         glm::vec2 heading, glm::vec2 viewport, glm::vec2 cell);

// Local UI state only. An unset focus follows the current player's ground position.
class TravelMap {
  public:
    static constexpr float guidance_height = 44.F;
    bool open() const;
    bool regional() const;
    std::span<glm::vec2 const> pins() const;
    void toggle();
    void switch_view();
    void recenter();
    void draw(Continent const &continent, glm::vec2 player, Translations const &text);
    void draw_guidance(glm::vec2 player, glm::vec2 heading, float scale) const;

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
