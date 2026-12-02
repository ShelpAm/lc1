#include "lc1/game/character/character-level.hpp"

#include "lc1/error.hpp"

#include <cmath>

namespace lc1 {

CharacterLevel::CharacterLevel(int value) : value_(value)
{
    if (value < 1)
        fail("invalid character level {}: minimum is 1", value);
}

float CharacterLevel::walk_speed() const
{
    return 4.5F + std::log(1.0F + agility());
}

} // namespace lc1
