#include "lc1/game/character/health.hpp"
#include "lc1/error.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
float Health::damage(float amount, float maximum)
{
    if (!std::isfinite(amount) || amount < 0)
        throw Error("damage must be finite and nonnegative");
    auto applied = std::min(amount, remaining(maximum));
    lost += applied;
    return applied;
}
} // namespace lc1
