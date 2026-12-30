#pragma once

#include "lc1/game/character/character-body.hpp"
#include "lc1/game/physics/gravity.hpp"

#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace lc1 {

class WorldCollision;

struct CharacterMotionSettings {
    float gravity = gravityf;
    float jump_height = 0.5F;
    double max_step_seconds = 1.0 / 60.0;
};

struct TravelCorridor {
    glm::vec2 low{}, high{};
    float half_width{};
    std::uint64_t revision{};
};

// Upright character collision and gravity. Owns motion state, never a second world pose.
// Position arguments refer to the owner's feet and are borrowed only during the call.
// Body parameters must remain valid; construction validates them through Character.
class CharacterMotion {
  public:
    // Resume at an already resolved position. Spawning here would snap a jump back to ground.
    struct State {
        CharacterMotionSettings settings{};
        bool on_ground{};
        float vertical_velocity{};
    };

    explicit CharacterMotion(State state)
        : settings_(state.settings), on_ground_(state.on_ground),
          vertical_velocity_(state.vertical_velocity)
    {
    }

    State state() const { return {settings_, on_ground_, vertical_velocity_}; }

    CharacterMotion(WorldCollision const &collision, CharacterBody const &body, glm::vec3 &position,
                    CharacterMotionSettings settings = {});

    void set_debug_flying(bool enabled);
    bool debug_flying() const;
    void request_jump();
    bool on_ground() const;

    bool resting(std::uint64_t revision, glm::vec3 position, CharacterBody const &body) const
    {
        return revision && resting_revision_ == revision && position == resting_position_ &&
               body == resting_body_ && !jump_requested_;
    }

    bool jump_pending() const { return jump_requested_; }

    float jump_height() const { return settings_.jump_height; }

    // Desired velocity is horizontal normally, or 3D during debug flight, in metres per second.
    // Consumes all finite, nonnegative time; a queued jump is consumed only once.
    void update(float delta_seconds, WorldCollision const &collision, CharacterBody const &body,
                glm::vec3 &position, glm::vec3 desired_velocity);
    void move(WorldCollision const &collision, CharacterBody const &body, glm::vec3 &position,
              glm::vec3 displacement);

  private:
    void step(float delta_seconds, WorldCollision const &collision, CharacterBody const &body,
              glm::vec3 &position, glm::vec3 desired_velocity);
    void advance_vertical(float delta_seconds, WorldCollision const &collision,
                          CharacterBody const &body, glm::vec3 &position);

    CharacterMotionSettings settings_;
    bool debug_flying_ = false;
    bool on_ground_ = false;
    float vertical_velocity_ = 0.0F;
    bool jump_requested_ = false;
    std::uint64_t resting_revision_{};
    glm::vec3 resting_position_{};
    CharacterBody resting_body_{};
    TravelCorridor corridor_;
};

// Stable simulation state. Render and save snapshots only receive the pose.
struct MountMotion {
    glm::vec3 position;
    CharacterMotion motion;
    float pace = 1;

    MountMotion(glm::vec3 start, WorldCollision const &world, CharacterBody const &body,
                CharacterMotionSettings settings)
        : position(start), motion(world, body, position, settings)
    {
    }
};
} // namespace lc1
