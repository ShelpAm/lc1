#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/physics/world-collision.hpp"

#include <glm/gtx/quaternion.hpp>

namespace lc1 {

void GaitRig::place_feet(scene::ModelState &pose, WorldCollision const &collision,
                         glm::mat4 const &model_to_world, CharacterBody const &body,
                         SavedPose &saved) const
{
    constexpr glm::vec3 up{0, 1, 0};
    auto const origin = glm::vec3{model_to_world[3]};
    std::array<JointPose, 2> feet;
    bool adjusted = false;
    for (std::size_t i = 0; i < feet.size(); ++i) {
        auto const &leg = legs[i];
        auto &foot = feet[i];
        foot = joint_in_pose(pose.definition(), pose.local_transforms(), leg.ankle);
        auto probe = glm::vec3{model_to_world * glm::vec4{foot.position, 1}};
        // Search the same vertical interval as a grounded step, but let each
        // foot find its own tread rather than sharing the body's footprint.
        probe.y = origin.y + body.step_height;
        auto const support =
            collision.support_below(probe, body.step_height + body.ground_snap_distance);
        if (!support || (support->height == origin.y && support->normal == up))
            continue;

        // Rotate around the sole, preserving the clip's heel roll and lift.
        // Character placement is upright, with yaw and scale already applied.
        auto const normal =
            glm::normalize(glm::transpose(glm::mat3{model_to_world}) * support->normal);
        foot.position.y += (support->height - origin.y) / model_to_world[1].y;
        foot.position += leg.rest.y * (normal - up);
        foot.rotation = glm::rotation(up, normal) * foot.rotation;
        adjusted = true;
    }
    // A jump can still be within stepping distance of a surface.
    if (adjusted && collision.support_below(origin, 0, body.half_width))
        plant(pose, feet, saved);
}

} // namespace lc1
