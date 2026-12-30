#include "lc1/game/camera/third-person-camera-controller.hpp"

#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/scene/camera.hpp"

#include <algorithm>

namespace lc1 {

void ThirdPersonCameraController::update(scene::FpsCamera &camera, CharacterPose const &player,
                                         Continent const &continent, std::span<Tree const> trees,
                                         std::span<OreNode const> ores,
                                         Terrain const *terrain) const
{
    auto const target = player.position() + glm::vec3{0, player.body.height * 0.5F, 0};
    auto const offset = -player.look_direction() * std::max(10.F, 1.6F * player.body.height);
    auto const fraction = player.debug_flying
                              ? 1.0F
                              : WorldCollision{continent, trees, ores, terrain}.camera_fraction(
                                    target, target + offset, 0.25F);
    camera.set_position(target + offset * fraction);
    camera.look_at(target);
}

} // namespace lc1
