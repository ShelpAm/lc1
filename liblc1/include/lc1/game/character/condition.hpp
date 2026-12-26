#pragma once

#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/simulation-settings.hpp"
#include <glm/vec3.hpp>
#include <optional>

namespace lc1 {
class WorldCollision;

class Stamina {
  public:
    float current() const { return current_; }

    bool exhausted() const { return exhausted_; }

    void spend(float amount);
    void update(float dt, bool sprinting, bool drawing, CharacterSettings const &settings);

  private:
    float current_ = 1;
    bool exhausted_ = false;
};

class Morale {
  public:
    Morale(float courage, float value, bool routing)
        : courage_(courage), value_(value), routing_(routing)
    {
    }

    float courage() const { return courage_; }

    float value() const { return value_; }

    bool routing() const { return routing_; }

    void update(float dt, std::optional<CombatPressure> pressure);
    void adjust(float delta, float discipline = 0);
    void on_damage(float fraction);

  private:
    float courage_, value_;
    bool routing_;
};

class Posture {
  public:
    explicit Posture(float crouch) : crouch_(crouch) {}

    float crouch() const { return crouch_; }

    float prone() const { return prone_; }

    bool wants_prone() const { return wants_prone_; }

    bool upright() const { return crouch_ == 0 && prone_ == 0; }

    void toggle_prone() { wants_prone_ = !wants_prone_; }

    CharacterBody collision_body(CharacterBody standing) const;
    float speed_scale(CharacterSettings const &settings) const;
    void update(float dt, bool crouch, CharacterSettings const &settings, CharacterBody standing,
                glm::vec3 feet, WorldCollision const &collision);

  private:
    float crouch_;
    float prone_ = 0;
    bool wants_prone_ = false;
};
} // namespace lc1
