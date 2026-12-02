#pragma once

namespace lc1 {

class CharacterLevel {
  public:
    CharacterLevel() = default;
    CharacterLevel(int value);

    int value() const { return value_; }

    float max_health() const { return 100.0F + static_cast<float>(value_); }

    float agility() const { return 0.1F * static_cast<float>(value_); }

    float walk_speed() const;

    bool allows_health_loss(float lost) const { return lost >= 0 && lost <= max_health(); }

  private:
    int value_ = 1;
};

} // namespace lc1
