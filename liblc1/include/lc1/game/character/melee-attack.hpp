#pragma once
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/continent/continent.hpp"
#include <optional>
#include <vector>

namespace lc1 {
struct AnimationMotion;
struct CharacterIntent;

// Contacts persist across samples and ticks until the next swing starts.
struct MeleeContacts {
    std::vector<CharacterId> characters;
    std::vector<unsigned> mounts;
    std::vector<std::uint32_t> trees, ores;
    bool struck_wall = false;
};

struct MeleeSweep {
    float begin, end;
    glm::vec3 from, to;
    float from_yaw, to_yaw;
    bool fixed_thrust;
    // Borrowed from the attack for immediate resolution before another swing starts.
    MeleeContacts *contacts = nullptr;
};

class MeleeAttack {
  public:
    explicit MeleeAttack(std::optional<AnimationMotion> const &animation);

    bool active() const { return elapsed_ < combat::swing_duration; }

    bool preparing() const { return preparing_; }

    bool unarmed() const { return unarmed_; }

    float progress() const { return elapsed_ / combat::swing_duration; }

    float duration() const { return duration_; }

    float phase() const;

    float windup() const { return windup_; }

    float active_end() const { return active_end_; }

    AttackDirection direction() const { return direction_; }

    std::uint64_t sequence() const { return sequence_; }

    WeaponProperty const &property() const { return property_; }

    std::optional<GroundBounds> bounds() const;
    std::optional<MeleeProgress> checkpoint() const;

    void restore(MeleeProgress const &saved, WeaponProperty property);
    void begin(WeaponProperty property);
    void prepare(CharacterIntent const &intent, Weapon const *weapon);
    std::optional<float> update_preparation(CharacterIntent const &intent, float cooldown);
    void interrupt();
    void advance(float dt, bool blocked, glm::vec3 from, glm::vec3 to, float from_yaw, float to_yaw,
                 bool stationary = false);

    void clear_sweep() { sweep_.reset(); }

    std::optional<MeleeSweep> take_sweep();
    std::optional<bool> take_shovel_stroke();
    static constexpr float blade_radius = .03F, sample_metres = .025F, sample_degrees = 2.F;

  private:
    float windup_ = combat::windup, active_end_ = combat::active_end, clip_duration_ = 0;
    float elapsed_ = combat::swing_duration; // Normalized to the default hit timeline.
    float duration_ = combat::swing_duration;
    std::uint64_t sequence_ = 0;
    AttackDirection direction_ = AttackDirection::Overhead;
    bool locked_ = false, preparing_ = false, unarmed_ = false;
    WeaponProperty property_{};
    std::optional<bool> shovel_fill_;
    MeleeContacts contacts_;
    std::optional<MeleeSweep> sweep_;
};
} // namespace lc1
