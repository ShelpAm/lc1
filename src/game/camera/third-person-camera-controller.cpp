#include "lc1/game/camera/third-person-camera-controller.hpp"

#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {

void ThirdPersonCameraController::set_angles(glm::vec2 angles)
{
    angles_ = angles;
}

void ThirdPersonCameraController::orbit(glm::vec2 look_delta)
{
    angles_.x -= look_delta.x * 0.05F;
    angles_.y = std::clamp(angles_.y - look_delta.y * 0.05F, -60.0F, 60.0F);
}

glm::vec3 ThirdPersonCameraController::heading() const
{
    auto const yaw = glm::radians(angles_.x);
    return {-std::sin(yaw), 0.0F, -std::cos(yaw)};
}

void ThirdPersonCameraController::update(scene::FpsCamera &camera, CharacterPose const &player,
                                         Continent const &continent) const
{
    auto const target = player.position() + glm::vec3{0, player.body.height * 0.5F, 0};
    auto const pitch = glm::radians(std::clamp(25.0F - angles_.y, -35.0F, 85.0F));
    auto const offset =
        -heading() * (10.0F * std::cos(pitch)) + glm::vec3{0, 10.0F * std::sin(pitch), 0};
    auto const fraction =
        player.debug_flying
            ? 1.0F
            : WorldCollision{continent}.camera_fraction(target, target + offset, 0.25F);
    camera.set_position(target + offset * fraction);
    camera.look_at(target);
}

} // namespace lc1
