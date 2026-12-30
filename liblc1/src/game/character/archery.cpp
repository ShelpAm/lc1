#include "lc1/game/character/archery.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/character-intent.hpp"
#include "lc1/game/character/condition.hpp"
#include "lc1/game/resources/catalog.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
std::uint32_t Archery::ammunition(game::Bag const &bag) const
{
    if (bag.quantity_of(preferred_ammo_))
        return preferred_ammo_;
    for (auto *type : {&game::arrow, &game::bodkin, &game::broadhead})
        if (bag.quantity_of(type->keyid))
            return type->keyid;
    return 0;
}

void Archery::tick(float dt)
{
    release_ = std::max(0.F, release_ - dt / .28F);
    if (!draw_)
        draw_seconds_ = 0;
}

std::optional<float> Archery::update(float dt, CharacterIntent const &intent,
                                     WeaponDefinition const &weapon, game::Bag &bag,
                                     Stamina &stamina, CharacterId shooter, glm::vec3 eye,
                                     float cooldown)
{
    if (!intent.hold_attack && !intent.release_attack) {
        draw_.reset();
        return {};
    }
    auto const aim = intent.point_direction;
    if (!std::isfinite(aim.x) || !std::isfinite(aim.y) || !std::isfinite(aim.z) ||
        glm::dot(aim, aim) == 0)
        throw Error("bow aim must be finite and nonzero");
    auto const profile = bow_profile(weapon.keyid());
    bool const crossbow = weapon.keyid() == game::crossbow.keyid;
    float const skill = skill_ * .01F;
    if (intent.hold_attack) {
        draw_seconds_ += dt;
        *draw_ = std::min(1.F, *draw_ + dt * (1 + .35F * skill) / profile.draw_time);
        if (!crossbow || *draw_ < 1)
            stamina.spend(dt * .09F);
    }
    auto const forward = glm::normalize(aim);
    auto const right = glm::cross(forward, glm::vec3{0, 1, 0});
    float const phase = draw_seconds_ * 4 + float(shooter.value % 17);
    float const sway =
        (1 - .72F * skill) *
        (.004F + (crossbow ? 0 : .084F * std::pow(std::max(0.F, .82F - stamina.current()), 2.F)));
    aim_ = glm::normalize(forward + sway * (right * std::sin(phase) +
                                            glm::cross(right, forward) * std::cos(phase * 1.4F)));
    if (!intent.release_attack)
        return {};
    float const power = *draw_;
    draw_.reset();
    auto const *ammo = game::find_resource(ammunition(bag));
    if (!ammo || (crossbow && power < 1) || !bag.remove(*ammo, 1))
        return {};
    auto const stats = weapon.property();
    float const speed = intent.lob_fraction > 0 ? profile.speed * intent.lob_fraction
                                                : std::lerp(12.F, profile.speed, power);
    shot_ = Arrow{shooter,
                  ++shots_,
                  eye,
                  aim_ * speed,
                  stats.attack * std::lerp(.35F, 1.F, power),
                  stats.range * (intent.lob_fraction > 0 ? 1.4F : 1.F),
                  ammo->keyid,
                  crossbow ? 2.F : 0.F};
    release_ = 1;
    return std::max(0.F, cooldown - bow_profile(game::bow.keyid).draw_time) * profile.recovery;
}
} // namespace lc1
