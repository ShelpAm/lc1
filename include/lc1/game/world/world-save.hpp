#pragma once

#include "lc1/game/session/save.hpp"

namespace lc1 {

class Character;
class Party;

// Runtime worlds must supply valid non-null party/faction and equipment/weapon links.
SerializedCharacter serialize_character(Character const &character);
SerializedParty serialize_party(Party const &party);

} // namespace lc1
