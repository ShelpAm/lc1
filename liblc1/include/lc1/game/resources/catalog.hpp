#pragma once

#include "lc1/game/resources/resource.hpp"

#include <array>
#include <cstdint>

namespace lc1::game {
// Immutable built-in definitions. Names and definitions have process lifetime.
// NOLINTBEGIN
// clang-format off
inline ResourceDefinition const moneta{.keyid=1, .name="Moneta", .category=ResourceCategory::Currency, .weight=10};
inline ResourceDefinition const grain{.keyid=10, .name="Grain", .category=ResourceCategory::Material, .weight=500};
inline ResourceDefinition const meal{.keyid=11, .name="Packed meal", .category=ResourceCategory::Material, .weight=250};
inline ResourceDefinition const sheep{.keyid=15, .name="Lamb", .category=ResourceCategory::Material, .weight=5000};
inline ResourceDefinition const wool{.keyid=16, .name="Wool", .category=ResourceCategory::Material, .weight=500};
inline ResourceDefinition const cloth{.keyid=17, .name="Cloth", .category=ResourceCategory::Material, .weight=500};
inline ResourceDefinition const wood{.keyid=2, .name="Wood", .category=ResourceCategory::Material, .weight=1000};
inline ResourceDefinition const pig_iron{.keyid=3, .name="Pig iron", .category=ResourceCategory::Material, .weight=2000};
inline ResourceDefinition const iron{.keyid=7, .name="Iron", .category=ResourceCategory::Material, .weight=3000};
inline ResourceDefinition const soil{.keyid=8, .name="Soil", .category=ResourceCategory::Material, .weight=500};
inline ResourceDefinition const stone{.keyid=18, .name="Stone", .category=ResourceCategory::Material, .weight=2000};
inline ResourceDefinition const shovel{.keyid=1009, .name="Shovel", .category=ResourceCategory::Equipment, .weight=1500};
inline ResourceDefinition const pickaxe{.keyid=1008, .name="Pickaxe", .category=ResourceCategory::Equipment, .weight=1800};
inline ResourceDefinition const iron_helmet{.keyid=4, .name="Iron helmet", .category=ResourceCategory::Equipment, .weight=2500, .salvage_moneta=2};

inline ResourceDefinition const body_armor{.keyid=5, .name="Body armor", .category=ResourceCategory::Equipment, .weight=4000};
inline ResourceDefinition const boots{.keyid=6, .name="Boots", .category=ResourceCategory::Equipment, .weight=1000};
inline ResourceDefinition const shield{.keyid=9, .name="Shield", .category=ResourceCategory::Equipment, .weight=3200};
inline ResourceDefinition const spear{.keyid=1010, .name="Spear", .category=ResourceCategory::Equipment, .weight=1900};
inline ResourceDefinition const sword{.keyid=1001, .name="Sword", .category=ResourceCategory::Equipment, .weight=1500};
inline ResourceDefinition const sword_2{.keyid=1002, .name="Sword", .category=ResourceCategory::Equipment, .weight=1500};
inline ResourceDefinition const sword_3{.keyid=1003, .name="Sword", .category=ResourceCategory::Equipment, .weight=1500};
inline ResourceDefinition const bodkin{.keyid=13, .name="Bodkin arrow", .category=ResourceCategory::Material, .weight=40};
inline ResourceDefinition const broadhead{.keyid=14, .name="Broadhead arrow", .category=ResourceCategory::Material, .weight=36};
inline ResourceDefinition const shortbow{.keyid=1011, .name="Shortbow", .category=ResourceCategory::Equipment, .weight=650};
inline ResourceDefinition const longbow{.keyid=1012, .name="Longbow", .category=ResourceCategory::Equipment, .weight=1100};
inline ResourceDefinition const recurve{.keyid=1013, .name="Recurve bow", .category=ResourceCategory::Equipment, .weight=850};
inline ResourceDefinition const crossbow{.keyid=1014, .name="Crossbow", .category=ResourceCategory::Equipment, .weight=2100};
inline ResourceDefinition const arrow{.keyid=12, .name="Arrow", .category=ResourceCategory::Material, .weight=35};
inline ResourceDefinition const bow{.keyid=1004, .name="Bow", .category=ResourceCategory::Equipment, .weight=1000};

inline ResourceDefinition const flashlight{.keyid=1005, .name="Flashlight", .category=ResourceCategory::Equipment, .weight=500};

inline ResourceDefinition const torch{.keyid=1006, .name="Torch", .category=ResourceCategory::Equipment, .weight=700};

inline ResourceDefinition const axe{.keyid=1007, .name="Axe", .category=ResourceCategory::Equipment, .weight=1800};

inline constexpr bool ammunition(std::uint32_t id){return id==12||id==13||id==14;}

// Pointers, so the named definitions above stay the only instances: a lookup returns the same
// object a recipe or a caller holds.
inline std::array const resources{&moneta, &wood, &pig_iron, &iron_helmet, &body_armor, &boots, &sword, &sword_2, &sword_3, &bow, &flashlight, &torch, &axe, &iron, &pickaxe, &soil, &shovel, &shield, &spear, &grain, &meal, &arrow, &bodkin, &broadhead, &sheep, &wool, &cloth, &shortbow, &longbow, &recurve, &crossbow, &stone};
// clang-format on
// NOLINTEND

// The only keyid to definition lookup. Callers validate a keyid at their entry point and can
// assume the result afterwards; editing the table is guarded by a uniqueness test rather than by
// an ordering rule, so entries stay in any order they are added in.
inline ResourceDefinition const *find_resource(std::uint32_t keyid)
{
    for (auto const *resource : resources)
        if (resource->keyid == keyid)
            return resource;
    return nullptr;
}
} // namespace lc1::game
