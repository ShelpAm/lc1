#pragma once

#include "lc1/game/character/character-proportions.hpp"

namespace lc1 {

// Body proportions and ground-following distances in metres. The placeholder mesh and the
// collision body are both built from these numbers, so the two cannot silently disagree.
inline constexpr float saddle_height = .55F;

struct Fall {
    static constexpr float duration = 1.6F;
    float remaining = 0;
    float vx = 0, vz = 0;
};

struct CharacterBody {
    float half_width = 0.3F;
    float height = 1.8F;
    float eye_height = 1.65F;
    // Maximum ledge/ramp rise followed while grounded, and maximum distance the body
    // snaps downward to remain attached to a slope.
    float step_height = 0.35F;
    float ground_snap_distance = 0.35F;

    // The person's proportions, before applying posture or a mount's collision envelope.
    constexpr CharacterBody scaled(CharacterProportions proportions) const
    {
        auto const extension = height * 0.55F * (proportions.leg_height_scale - 1);
        return {.half_width = half_width * proportions.scale,
                .height = (height + extension) * proportions.scale,
                .eye_height = (eye_height + extension) * proportions.scale,
                .step_height = step_height * proportions.scale,
                .ground_snap_distance = ground_snap_distance * proportions.scale};
    }

    bool operator==(CharacterBody const &) const = default;
};

} // namespace lc1
