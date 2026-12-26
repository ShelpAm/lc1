#pragma once
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/waypoint.hpp"

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace lc1 {
class PatrolAiCharacterController : public AiCharacterController {
  public:
    PatrolAiCharacterController(AiContext const &context, std::vector<Waypoint> path,
                                float arrival_radius,
                                std::optional<glm::vec3> resume_near = std::nullopt);
    bool patrolling() const override;

    std::span<Waypoint const> path() const { return path_; }

    std::size_t target() const { return current_target_; }

    float wait_remaining() const { return wait_remaining_; }

    float arrival_radius() const { return arrival_radius_; }

    void resume_at(std::size_t target, float wait);

    // Called by the world after settling the visit at the first stop.
    void depart(std::vector<Waypoint> trip);
    void wait_for_trade(float seconds);

    std::optional<Waypoint> take_market_visit() { return std::exchange(visit_, std::nullopt); }

  protected:
    bool allows_coarse_update() const override
    {
        return autonomous() && !path_[current_target_].sprint;
    }

    CharacterIntent decide_behavior(float delta_seconds) override;

  private:
    std::vector<Waypoint> path_;
    std::size_t current_target_ = 0;
    float arrival_radius_;
    float wait_remaining_ = 0;
    std::optional<Waypoint> visit_;
};
} // namespace lc1
