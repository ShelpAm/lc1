#include "lc1/game/character/loadout.hpp"
#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/resources/catalog.hpp"
#include <utility>

namespace lc1 {
using game::find_resource;

Loadout::Loadout(Slots slots, Weapon *hand, std::uint32_t stowed_bow)
    : slots_(std::move(slots)), hand_(hand), stowed_bow_(stowed_bow)
{
}

std::optional<std::uint32_t> Loadout::main_hand_id() const
{
    if (!hand_)
        return {};
    return hand_->definition().keyid();
}

std::uint32_t Loadout::stowed_bow(game::Bag const &bag) const
{
    return stowed_bow_ && bag.quantity_of(stowed_bow_) ? stowed_bow_ : 0;
}

bool Loadout::ranged() const
{
    return hand_ && hand_->definition().kind() == WeaponKind::Ranged;
}

bool Loadout::flashlight_on() const
{
    return light_ && hand_ && hand_->definition().action() == WeaponAction::ToggleLight;
}

bool Loadout::equip(game::Bag &bag, game::ResourceDefinition const &resource, Equipment &equipment)
{
    auto const previous = slots_.find(equipment.type());
    auto candidate = bag;
    if (!candidate.exchange(&resource, previous == slots_.end()
                                           ? nullptr
                                           : find_resource(previous->second->keyid())))
        return false;
    // Allocate a new slot before committing the inventory.
    slots_.insert_or_assign(equipment.type(), &equipment);
    bag = std::move(candidate);
    return true;
}

bool Loadout::unequip(game::Bag &bag, EquipmentType slot)
{
    auto found = slots_.find(slot);
    if (found == slots_.end() || !bag.exchange(nullptr, find_resource(found->second->keyid())))
        return false;
    slots_.erase(found);
    return true;
}

bool Loadout::equip(game::Bag &bag, game::ResourceDefinition const &resource, Weapon &weapon,
                    WeaponChange change)
{
    if (!bag.exchange(&resource, hand_ ? find_resource(hand_->definition().keyid()) : nullptr))
        return false;
    stowed_bow_ = change == WeaponChange::Combat && ranged() ? hand_->definition().keyid() : 0;
    hand_ = &weapon;
    light_ = false;
    return true;
}

bool Loadout::unequip_weapon(game::Bag &bag)
{
    if (!hand_ || !bag.exchange(nullptr, find_resource(hand_->definition().keyid())))
        return false;
    hand_ = nullptr;
    stowed_bow_ = 0;
    light_ = false;
    return true;
}

bool Loadout::remove_item(std::uint32_t resource)
{
    if (hand_ && hand_->definition().keyid() == resource) {
        hand_ = nullptr;
        stowed_bow_ = 0;
        light_ = false;
        return true;
    }
    return std::erase_if(slots_, [&](auto &e) { return e.second->keyid() == resource; }) != 0;
}
} // namespace lc1
