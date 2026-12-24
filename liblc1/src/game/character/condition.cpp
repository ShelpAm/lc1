#include "lc1/game/character/condition.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include <algorithm>

namespace lc1 {
void Stamina::spend(float amount)
{
    current_ = std::max(0.F, current_ - amount);
}

void Stamina::update(float dt, bool sprinting, bool drawing, CharacterSettings const &settings)
{
    if (sprinting)
        spend(dt / settings.sprint_seconds);
    else if (!drawing)
        current_ = std::min(1.F, current_ + dt * settings.stamina_recovery_per_second);
    if (current_ == 0)
        exhausted_ = true;
    else if (current_ >= settings.sprint_resume_fraction)
        exhausted_ = false;
}

void Morale::update(float dt, std::optional<CombatPressure> pressure)
{
    if (!pressure) {
        if (value_ < 1.F)
            adjust(.022F * dt);
    }
    else if (pressure->value > 0)
        adjust(-dt * .12F * pressure->value * (1.F - .5F * pressure->training), pressure->training);
}

void Morale::adjust(float delta, float discipline)
{
    value_ = std::clamp(value_ + delta, 0.F, 1.F);
    routing_ = combat::routing(routing_, value_, discipline);
}

void Morale::on_damage(float fraction)
{
    adjust(-fraction * (1.F - .5F * courage_));
}

CharacterBody Posture::collision_body(CharacterBody standing) const
{
    float const scale = glm::mix(1 - .2F * glm::smoothstep(0.F, 1.F, crouch_), .22F,
                                 glm::smoothstep(0.F, 1.F, prone_));
    standing.height *= scale;
    standing.eye_height *= scale;
    return standing;
}

float Posture::speed_scale(CharacterSettings const &settings) const
{
    return glm::mix(glm::mix(1.F, settings.crouch_speed_scale, crouch_), settings.prone_speed_scale,
                    prone_);
}

void Posture::update(float dt, bool crouch, CharacterSettings const &settings,
                     CharacterBody standing, glm::vec3 feet, WorldCollision const &collision)
{
    auto next = *this;
    next.crouch_ = std::clamp(crouch_ + (crouch ? 1 : -1) * dt / settings.crouch_seconds, 0.F, 1.F);
    next.prone_ =
        std::clamp(prone_ + (wants_prone_ ? 1 : -1) * dt / settings.prone_seconds, 0.F, 1.F);
    auto body = next.collision_body(standing);
    if (body.height <= collision_body(standing).height ||
        collision.can_stand(feet, body.half_width, body.height))
        *this = next;
}
} // namespace lc1
