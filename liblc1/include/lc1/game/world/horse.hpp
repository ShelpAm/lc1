#pragma once
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/health.hpp"
#include "lc1/game/physics/hitbox.hpp"
#include <compare>
#include <rfl/DefaultVal.hpp>

namespace lc1 {
struct HorseId {
    unsigned value;
    auto operator<=>(HorseId const &) const = default;
};

struct HorseAi {
    float flee_seconds = 0;
    float danger_x = 0, danger_z = 0;
    glm::vec3 decide(glm::vec3 position, float dt);
};

struct Horse {
    unsigned keyid, owner, rider;
    float x, y, z, yaw;
    rfl::DefaultVal<Health> health{};
    rfl::DefaultVal<HorseAi> ai{};
    rfl::DefaultVal<float> reaction{0};
    rfl::DefaultVal<float> speed{0};
    static constexpr float reach = 2.F;
    static constexpr float radius = .42F;
    static constexpr float max_health = 100.F;
    static constexpr float collapse_seconds = .65F;
    static constexpr CharacterBody body{radius, 1.95F, 1.72F};

    constexpr HorseId id() const { return {keyid}; }

    constexpr glm::vec3 position() const { return {x, y, z}; }

    float hp() const { return health.value().remaining(max_health); }

    bool dead() const { return hp() == 0; }

    void place(glm::vec3 p, float angle)
    {
        x = p.x;
        y = p.y;
        z = p.z;
        yaw = angle;
    }

    std::optional<float> intersect(glm::vec3 from, glm::vec3 to, float radius) const;
};
} // namespace lc1
