#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {
PatrolAiCharacterController::PatrolAiCharacterController(AiContext const &context,
                                                         std::vector<Waypoint> path,
                                                         float arrival_radius,
                                                         std::optional<glm::vec3> resume_near)
    : AiCharacterController(context), path_(std::move(path)), arrival_radius_(arrival_radius)
{
    if (path_.empty())
        throw Error("patrol needs a nonempty route");
    if (resume_near) {
        auto const nearest = std::ranges::min_element(path_, {}, [&](Waypoint const &point) {
            return glm::distance(point.position, *resume_near);
        });
        current_target_ = static_cast<std::size_t>(nearest - path_.begin());
    }
    else
        current_target_ = path_.size() > 1 ? 1 : 0;
}

void PatrolAiCharacterController::resume_at(std::size_t target, float wait)
{
    if (target >= path_.size() || !(wait >= 0 && wait <= path_[target].wait_seconds))
        throw Error("invalid patrol progress at waypoint {}", target);
    current_target_ = target;
    wait_remaining_ = wait;
}

void PatrolAiCharacterController::depart(std::vector<Waypoint> trip)
{
    path_ = std::move(trip);
    resume_at(wait_remaining_ > 0 ? 0 : 1, wait_remaining_);
}

void PatrolAiCharacterController::wait_for_trade(float seconds)
{
    auto const home = path_.front();
    path_ = {home, {home.position, seconds}};
    resume_at(1, seconds);
}

bool PatrolAiCharacterController::patrolling() const
{
    return autonomous();
}

CharacterIntent PatrolAiCharacterController::decide_behavior(float delta_seconds)
{
    auto const &character = this->character();
    CharacterIntent intent;

    if (path_.size() == 1) {
        wait_remaining_ = std::max(0.0F, wait_remaining_ - delta_seconds);
        if (wait_remaining_ == 0.0F)
            wait_remaining_ = path_[0].wait_seconds;
        return intent;
    }

    auto const &stop = path_[current_target_];
    float remaining = delta_seconds;
    if (wait_remaining_ == 0 && glm::distance(character.position(), stop.position) <=
                                    (stop.sprint ? 2.1F : arrival_radius_)) {
        if (stop.market)
            visit_ = stop;
        wait_remaining_ = stop.wait_seconds;
        if (wait_remaining_ == 0) {
            current_target_ = (current_target_ + 1) % path_.size();
            return intent;
        }
    }
    if (wait_remaining_ > 0) {
        remaining -= wait_remaining_;
        wait_remaining_ = std::max(0.F, -remaining);
        if (remaining < 0)
            return intent;
        current_target_ = (current_target_ + 1) % path_.size();
        if (remaining == 0)
            return intent;
    }
    auto const &target = path_[current_target_];
    auto const to_target = target.position - character.position();
    if (glm::length(to_target) > 1e-12F) {
        auto const direction = glm::normalize(to_target);
        // Character owns speed, collision and body turning; the patrol only asks to move.
        // A low-frequency step must not overshoot a short leg and oscillate.
        float const stride = character.walk_speed() * delta_seconds;
        float scale = delta_seconds > 0 ? remaining / delta_seconds : 1.F;
        if (!target.sprint && stride > 0)
            scale = std::min(scale, glm::length(to_target) / stride);
        intent.move = glm::vec2{direction.x, direction.z} * scale;
        intent.face_movement = true;
        steer_around(intent, glm::length(to_target));
        intent.gait = target.sprint ? Gait::Sprint : Gait::Walk;
    }

    return intent;
}

} // namespace lc1
