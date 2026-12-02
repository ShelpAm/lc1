#include "lc1/game/camera/first-person-camera-controller.hpp"

#include "lc1/game/character/character-pose.hpp"
#include "lc1/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {

void FirstPersonCameraController::remember_angles(CharacterPose const &player)
{
    remembered_angles_ = {player.body_yaw() + player.look_yaw(), player.look_pitch()};
}

glm::vec2 FirstPersonCameraController::remembered_angles() const
{
    return remembered_angles_;
}

void FirstPersonCameraController::update(scene::FpsCamera &camera, CharacterPose const &player,
                                         std::optional<glm::mat4> const &eye_transform) const
{
    auto direction = player.look_direction();
    auto position = player.eye_position();
    if (eye_transform) {
        position = glm::vec3{(*eye_transform)[3]};
        // Imported bones may have flipped or stretched axes; mouse pitch uses world up.
        auto const forward = glm::normalize(-glm::vec3{(*eye_transform)[2]});
        auto const yaw = std::atan2(-forward.x, -forward.z) + glm::radians(player.look_yaw());
        auto const pitch = glm::radians(std::clamp(
            glm::degrees(std::asin(std::clamp(forward.y, -1.0F, 1.0F))) + player.look_pitch(),
            -89.0F, 89.0F));
        direction = {-std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                     -std::cos(yaw) * std::cos(pitch)};
    }
    camera.set_position(position);
    camera.look_at(position + direction);
}

} // namespace lc1
