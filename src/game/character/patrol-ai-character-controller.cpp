#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/character.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {
PatrolAiCharacterController::PatrolAiCharacterController(DialogSystem const &dialogs,
                                                         CharacterLookup characters,
                                                         std::vector<Waypoint> path,
                                                         float arrival_radius,
                                                         std::optional<glm::vec3> resume_near)
    : AiCharacterController(dialogs, std::move(characters)), path_(std::move(path)),
      arrival_radius_(arrival_radius)
{
    if (path_.empty())
        fail("patrol needs a nonempty route");
    if (resume_near) {
        auto const nearest = std::ranges::min_element(path_, {}, [&](Waypoint const &point) {
            return glm::distance(point.position, *resume_near);
        });
        current_target_ = static_cast<std::size_t>(nearest - path_.begin());
    }
    else
        current_target_ = path_.size() > 1 ? 1 : 0;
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

    if (wait_remaining_ > 0.0F) {
        wait_remaining_ = std::max(0.0F, wait_remaining_ - delta_seconds);
        if (wait_remaining_ == 0.0F)
            current_target_ = (current_target_ + 1) % path_.size();
        return intent;
    }

    auto const &target = path_[current_target_];
    float const arrival = target.sprint ? 2.1F : arrival_radius_;
    if (glm::distance(character.position(), target.position) <= arrival) {
        wait_remaining_ = target.wait_seconds;
        if (wait_remaining_ == 0.0F)
            current_target_ = (current_target_ + 1) % path_.size();
        return intent;
    }

    auto const to_target = target.position - character.position();
    if (glm::length(to_target) > 1e-12F) {
        auto const direction = glm::normalize(to_target);
        // Character owns speed, collision and body turning; the patrol only asks to move.
        intent.move = glm::vec2{direction.x, direction.z};
        intent.face_movement = true;
        intent.sprint = target.sprint;
    }

    return intent;
}

} // namespace lc1
