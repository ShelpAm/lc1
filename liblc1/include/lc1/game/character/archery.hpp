#pragma once
#include "lc1/game/character/weapon.hpp"
#include <optional>
#include <utility>

namespace lc1 {
namespace game {
class Bag;
}
class Stamina;
struct CharacterIntent;

class Archery {
  public:
    explicit Archery(unsigned skill) : skill_(skill) {}

    std::uint64_t shots() const { return shots_; }

    unsigned skill() const { return skill_; }

    std::optional<float> draw() const { return draw_; }

    glm::vec3 aim() const { return aim_; }

    float release() const { return release_; }

    std::uint32_t ammunition(game::Bag const &bag) const;

    void practice()
    {
        if (skill_ < 100)
            ++skill_;
    }

    void prefer(std::uint32_t id) { preferred_ammo_ = id; }

    void begin() { draw_ = 0; }

    void tick(float dt);

    void interrupt()
    {
        draw_.reset();
        release_ = 0;
    }

    // Only a successfully released shot starts the shared weapon recovery.
    std::optional<float> update(float dt, CharacterIntent const &intent,
                                WeaponDefinition const &weapon, game::Bag &bag, Stamina &stamina,
                                CharacterId shooter, glm::vec3 eye, float cooldown);

    std::optional<Arrow> take_arrow() { return std::exchange(shot_, std::nullopt); }

  private:
    unsigned skill_;
    std::optional<float> draw_;
    float draw_seconds_ = 0, release_ = 0;
    std::uint32_t preferred_ammo_ = 12;
    glm::vec3 aim_{0, 0, -1};
    std::uint64_t shots_ = 0;
    std::optional<Arrow> shot_;
};
} // namespace lc1
