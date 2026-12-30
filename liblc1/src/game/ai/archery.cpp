#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include <algorithm>
#include <cmath>
#include <random>

namespace lc1 {
std::optional<CharacterIntent> AiCharacterController::aim_bow(Character const &target,
                                                              Weapon const &weapon, bool lob) const
{
    auto const &shooter = character();
    if (!shooter.ammunition() || shooter.reacting_to_hit())
        return {};
    auto const &def = weapon.definition();
    auto const from = shooter.eye_position();
    auto const to = target.position() + glm::vec3{0, target.height() * .71F, 0};
    float const range = def.property().range;
    float const distance = glm::distance(from, to);
    if (distance <= 0 || distance > range)
        return {};
    auto const g = context_->gravity;
    auto const profile = bow_profile(def.keyid());
    float const speed = profile.speed;
    float const skill = shooter.archery().skill() * .01F;
    auto const estimated_velocity = target.velocity() * std::lerp(.7F, 1.F, skill);
    float flight = distance / speed;
    glm::vec3 launch{};
    // Iterate the intercept time using the last measured target velocity. Lob at reduced speed.
    lob = lob && distance > 5 && g > 0 && def.keyid() != game::crossbow.keyid;
    for (int pass = 0; pass < 5; ++pass) {
        auto delta = to + estimated_velocity * flight - from;
        float const d2 = glm::dot(delta, delta);
        if (d2 < .001F || d2 > range * range)
            return {};
        if (lob) {
            auto const flat = glm::length(glm::vec2{delta.x, delta.z});
            float const rise = .85F * flat - delta.y;
            if (rise <= 0)
                return {};
            flight = std::sqrt(2 * rise / g);
        }
        else {
            float const b = speed * speed - g * delta.y;
            float const det = b * b - g * g * d2;
            if (det < 0 || b <= 0)
                return {};
            flight = std::sqrt(2 * d2 / (b + std::sqrt(det)));
        }
        delta.y += .5F * g * flight * flight;
        launch = delta / flight;
    }
    if (lob && glm::length(launch) > speed)
        return {};
    if (!context_->clear_shot(shooter, target, launch, flight, lob))
        return {};
    glm::vec2 retreat{};
    auto flat = glm::vec2{from.x - to.x, from.z - to.z};
    if (distance < 5 && glm::length(flat) > .01F) {
        flat = glm::normalize(flat);
        if (!context_->collision()->segment_blocked(from, from + glm::vec3{flat.x, 0, flat.y},
                                                    shooter.half_width()))
            retreat = flat;
    }
    auto aim = glm::normalize(launch);
    if (shooter.archery().draw().value_or(0) >= 1.F) {
        // Sample once at release, after checking the intended lane. Never reroll a miss.
        std::minstd_rand random{shooter.id().value * 2654435761U +
                                static_cast<std::uint32_t>(shooter.archery().shots()) *
                                    2246822519U};
        auto deviation = [&] {
            // Triangular distribution concentrates shots near the sight line.
            float const first = static_cast<float>(random());
            return (first - static_cast<float>(random())) / static_cast<float>(random.max());
        };
        auto const right = glm::cross(aim, glm::vec3{0, 1, 0});
        float const motion =
            shooter.horizontal_speed() + std::abs(glm::dot(target.velocity(), right));
        float const spread =
            profile.aim_spread * std::lerp(1.F, .28F, skill) * (1.F + std::min(1.F, .2F * motion));
        float const horizontal = deviation();
        float const vertical = deviation();
        aim =
            glm::normalize(aim + spread * (horizontal * right + vertical * glm::cross(right, aim)));
    }
    CharacterIntent intent;
    intent.body_direction = glm::vec3{aim.x, 0, aim.z};
    intent.point_direction = aim;
    intent.lob_fraction = lob ? glm::length(launch) / speed : 0;
    intent.move = retreat;
    auto const draw = shooter.archery().draw();
    intent.swing_weapon = !draw;
    intent.release_attack = draw && *draw >= 1;
    intent.hold_attack = !intent.release_attack;
    return intent;
}
} // namespace lc1
