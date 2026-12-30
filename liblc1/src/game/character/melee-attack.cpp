#include "lc1/game/character/melee-attack.hpp"
#include "lc1/game/character/animation-motion.hpp"
#include "lc1/game/character/character-intent.hpp"
#include <algorithm>
#include <utility>

namespace lc1 {
MeleeAttack::MeleeAttack(std::optional<AnimationMotion> const &animation)
{
    if (animation) {
        windup_ = animation->attack_start;
        active_end_ = animation->attack_end;
        clip_duration_ = (*animation)[CharacterAnimation::Attack].duration;
    }
}

void MeleeAttack::restore(MeleeProgress const &saved, WeaponProperty property)
{
    direction_ = saved.direction.value();
    locked_ = true;
    unarmed_ = saved.unarmed;
    property_ = property;
    duration_ = std::max(property.attack_duration, clip_duration_);
    elapsed_ = saved.elapsed;
    contacts_.mounts = saved.mount_victims.value();
    contacts_.struck_wall = saved.struck_wall.value();
    for (auto id : saved.victims)
        contacts_.characters.push_back({id});
}

std::optional<MeleeProgress> MeleeAttack::checkpoint() const
{
    if (!active() || preparing_)
        return {};
    MeleeProgress state{elapsed_, unarmed_, {}, direction_};
    state.mount_victims = contacts_.mounts;
    state.struck_wall = contacts_.struck_wall;
    for (auto id : contacts_.characters)
        state.victims.push_back(id.value);
    return state;
}

void MeleeAttack::begin(WeaponProperty property)
{
    ++sequence_;
    elapsed_ = 0;
    duration_ = std::max(property.attack_duration, clip_duration_);
    property_ = property;
    contacts_.characters.clear();
    contacts_.mounts.clear();
    contacts_.trees.clear();
    contacts_.ores.clear();
    contacts_.struck_wall = false;
    shovel_fill_.reset();
}

void MeleeAttack::prepare(CharacterIntent const &intent, Weapon const *weapon)
{
    unarmed_ = intent.unarmed || !weapon;
    if (!unarmed_ && weapon->definition().action() == WeaponAction::DigTerrain)
        shovel_fill_ = intent.fill_soil;
    direction_ = intent.attack_direction.value_or(AttackDirection::Overhead);
    locked_ = intent.attack_direction.has_value();
    preparing_ = intent.hold_attack && !intent.release_attack;
}

std::optional<float> MeleeAttack::update_preparation(CharacterIntent const &intent, float cooldown)
{
    if (!preparing_)
        return {};
    if (!locked_ && intent.attack_direction) {
        direction_ = *intent.attack_direction;
        locked_ = true;
    }
    if (intent.release_attack) {
        preparing_ = false;
        return cooldown;
    }
    if (!intent.hold_attack) {
        interrupt();
        return 0;
    }
    return {};
}

void MeleeAttack::interrupt()
{
    preparing_ = false;
    elapsed_ = combat::swing_duration;
    sweep_.reset();
}

void MeleeAttack::advance(float dt, bool blocked, glm::vec3 from, glm::vec3 to, float from_yaw,
                          float to_yaw, bool stationary)
{
    float const begin = elapsed_;
    auto const delta = dt * combat::swing_duration / duration_;
    elapsed_ = std::min(preparing_ ? windup_ : combat::swing_duration, elapsed_ + delta);
    if (elapsed_ > begin && !blocked && !preparing_ && begin < active_end_ && elapsed_ > windup_)
        sweep_ =
            MeleeSweep{begin,
                       begin + delta,
                       from,
                       to,
                       from_yaw,
                       to_yaw,
                       stationary && direction_ == AttackDirection::Thrust && from_yaw == to_yaw};
}

float MeleeAttack::phase() const
{
    if (!active())
        return 2;
    if (elapsed_ < windup_)
        return elapsed_ / windup_ - 1;
    if (elapsed_ < active_end_)
        return (elapsed_ - windup_) / (active_end_ - windup_);
    return 1 + (elapsed_ - active_end_) / (combat::swing_duration - active_end_);
}

std::optional<bool> MeleeAttack::take_shovel_stroke()
{
    if (!sweep_ || !shovel_fill_)
        return {};
    return std::exchange(shovel_fill_, std::nullopt);
}

std::optional<MeleeSweep> MeleeAttack::take_sweep()
{
    if (sweep_)
        sweep_->contacts = &contacts_;
    return std::exchange(sweep_, std::nullopt);
}

std::optional<GroundBounds> MeleeAttack::bounds() const
{
    if (!sweep_)
        return {};
    auto const &sweep = *sweep_;
    auto const max_sample_padding =
        (sample_metres + property_.range * glm::radians(sample_degrees)) * .5F;
    auto const margin = property_.range + blade_radius + max_sample_padding;
    glm::vec2 const from{sweep.from.x, sweep.from.z}, to{sweep.to.x, sweep.to.z};
    return GroundBounds{glm::min(from, to) - margin, glm::max(from, to) + margin};
}
} // namespace lc1
