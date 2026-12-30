#pragma once

#include "lc1/game/continent/continent.hpp"

namespace lc1 {

namespace scene {
class FpsCamera;
} // namespace scene

// Camera lock is independent of cursor capture. All state belongs to this scene.
// Inputs are finite; update/pan use nonnegative simulation time validated by GameWorld.
class ObliqueCameraController {
  public:
    explicit ObliqueCameraController(glm::vec3 player_position, float map_span = 0);

    void toggle_lock();

    void set_height_limits(float min_height, float max_height);
    void zoom(float scroll);
    void frame_player(glm::vec3 position, float height);
    void recenter(glm::vec3 player_position);
    void set_recenter_held(bool held);
    void pan(float delta_seconds, glm::vec2 direction, GroundBounds bounds);
    void update(float delta_seconds, scene::FpsCamera &camera, glm::vec3 player_position);
    void apply(scene::FpsCamera &camera) const;

    bool locked() const;

    glm::vec3 center() const;

    // Target vertical span on the plane through center(), perpendicular to the viewing direction.
    // The displayed span approaches this target with the same smoothing as recenter.
    // Perspective zoom changes camera distance; apparent size still varies with depth.
    float view_height() const;

  private:
    bool locked_ = true;
    bool recenter_held_ = false;
    glm::vec3 center_;
    glm::vec3 smoothed_center_;
    static constexpr float default_span = 48.F;
    float player_span_ = default_span;
    float view_height_ = player_span_;
    float smoothed_view_height_ = player_span_;
    float min_view_height_ = 16.0F;
    float max_view_height_ = 64 * 96.0F;
};

} // namespace lc1
