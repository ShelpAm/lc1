#pragma once

#include "lc1/game/character/character-id.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/character/model-config.hpp"
#include <glm/vec3.hpp>

#include <cstdint>
#include <string_view>

namespace lc1 {

class Character;

enum class WeaponAction : std::uint8_t {
    MeleeAttack,
    RangedAttack,
    ToggleLight,
    Torch,
    ChopTree,
    MineOre,
    DigTerrain
};
enum class WeaponKind : std::uint8_t { Melee, Ranged, Tool };

constexpr bool can_guard(WeaponAction action)
{
    return action == WeaponAction::MeleeAttack || action == WeaponAction::ChopTree ||
           action == WeaponAction::MineOre;
}

struct BowProfile {
    float speed, draw_time, recovery;
    // Maximum per-axis tangent error for a stationary novice AI.
    float aim_spread;
};

constexpr BowProfile bow_profile(std::uint32_t id)
{
    switch (id) {
    case 1011:
        return {30, .65F, .65F, .11F};
    case 1012:
        return {48, 1.45F, 1.1F, .064F};
    case 1013:
        return {42, .85F, .85F, .072F};
    case 1014:
        return {54, 1.8F, 1.5F, .047F};
    default:
        return {36, 1, 1, .083F};
    }
}

struct Arrow {
    CharacterId shooter;
    std::uint64_t sequence;
    glm::vec3 position;
    glm::vec3 velocity;
    float damage;
    float remaining;
    std::uint32_t ammo = 12;
    float penetration = 0;
};

struct WeaponProperty {
    float attack;
    float range;
    float attack_duration = combat::swing_duration;
};

// Copyable definition data for save/presentation snapshots; no runtime behavior.
class WeaponDefinition {
  public:
    WeaponDefinition(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config,
                     WeaponAction action);

    std::uint32_t keyid() const;

    WeaponAction action() const { return action_; }

    WeaponKind kind() const
    {
        switch (action_) {
        case WeaponAction::MeleeAttack:
            return WeaponKind::Melee;
        case WeaponAction::RangedAttack:
            return WeaponKind::Ranged;
        case WeaponAction::ToggleLight:
        case WeaponAction::Torch:
        case WeaponAction::DigTerrain:
        case WeaponAction::MineOre:
        case WeaponAction::ChopTree:
            return WeaponKind::Tool;
        }
        return WeaponKind::Tool;
    }

    WeaponProperty property() const;

    ModelConfig const &model_config() const;

  private:
    std::uint32_t keyid_;
    WeaponProperty property_;
    ModelConfig model_config_;
    WeaponAction action_;
};

// Shared weapon behavior owns its definition. Per-character use state stays on Character.
class Weapon {
  public:
    virtual ~Weapon() = default;

    WeaponDefinition const &definition() const;

    virtual void use(Character &user) const = 0;

  protected:
    Weapon(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config,
           WeaponAction action);

  private:
    WeaponDefinition definition_;
};

class MeleeWeapon final : public Weapon {
  public:
    MeleeWeapon(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class Shovel final : public Weapon {
  public:
    Shovel(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class Pickaxe final : public Weapon {
  public:
    Pickaxe(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class Axe final : public Weapon {
  public:
    Axe(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class RangedWeapon final : public Weapon {
  public:
    RangedWeapon(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class Flashlight final : public Weapon {
  public:
    Flashlight(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

class Torch final : public Weapon {
  public:
    Torch(std::uint32_t keyid, WeaponProperty property, ModelConfig model_config = {});
    void use(Character &user) const override;
};

} // namespace lc1
