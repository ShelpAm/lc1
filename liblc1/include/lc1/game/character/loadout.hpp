#pragma once
#include "lc1/game/character/equipment.hpp"
#include <map>
#include <optional>

namespace lc1 {
namespace game {
class Bag;
struct ResourceDefinition;
} // namespace game
class Weapon;

enum class WeaponChange { Manual, Combat };

// Borrowed definitions outlive their wearers. Each successful change commits the bag and slot
// together.
class Loadout {
  public:
    using Slots = std::map<EquipmentType, Equipment *>;
    Loadout(Slots slots, Weapon *hand, std::uint32_t stowed_bow);

    Slots const &slots() const { return slots_; }

    Weapon *main_hand() const { return hand_; }

    std::optional<std::uint32_t> main_hand_id() const;
    std::uint32_t stowed_bow(game::Bag const &bag) const;
    bool ranged() const;
    bool flashlight_on() const;

    void set_flashlight(bool on) { light_ = on; }

    bool equip(game::Bag &bag, game::ResourceDefinition const &resource, Equipment &equipment);
    bool unequip(game::Bag &bag, EquipmentType slot);
    bool equip(game::Bag &bag, game::ResourceDefinition const &resource, Weapon &weapon,
               WeaponChange change);
    bool unequip_weapon(game::Bag &bag);
    bool remove_item(std::uint32_t resource);

  private:
    Slots slots_;
    Weapon *hand_;
    std::uint32_t stowed_bow_;
    bool light_ = false;
};
} // namespace lc1
