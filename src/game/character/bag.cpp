#include "lc1/game/character/bag.hpp"

#include <limits>

namespace lc1::game {
namespace {
bool fits(Resource const &resource, std::uint32_t quantity, std::uint32_t held,
          std::uint32_t available_weight)
{
    return static_cast<std::uint64_t>(resource.weight) * quantity <= available_weight &&
           quantity <= std::numeric_limits<std::uint32_t>::max() - held;
}
} // namespace

Bag::Bag(std::uint32_t max_weight) : max_weight_(max_weight)
{
}

bool Bag::add(Resource const &resource, std::uint32_t quantity)
{
    if (!fits(resource, quantity, quantity_of(resource.keyid), max_weight_ - total_weight_))
        return false;

    if (quantity == 0)
        return true;

    quantities_[resource.keyid] += quantity;
    total_weight_ += resource.weight * quantity;
    return true;
}

bool Bag::remove(Resource const &resource, std::uint32_t quantity)
{
    if (quantity == 0)
        return true;

    auto const found = quantities_.find(resource.keyid);
    if (found == quantities_.end() || found->second < quantity)
        return false;

    found->second -= quantity;
    total_weight_ -=
        static_cast<std::uint32_t>(static_cast<std::uint64_t>(resource.weight) * quantity);
    if (found->second == 0)
        quantities_.erase(found);
    return true;
}

std::uint32_t Bag::quantity_of(std::uint32_t keyid) const
{
    auto const found = quantities_.find(keyid);
    return found == quantities_.end() ? 0 : found->second;
}

bool Bag::can_exchange(Resource const *taken, Resource const *returned) const
{
    if (taken && quantity_of(taken->keyid) == 0)
        return false;
    if (!returned || (taken && taken->keyid == returned->keyid))
        return true;
    auto const space = max_weight_ - total_weight_ + (taken ? taken->weight : 0);
    return fits(*returned, 1, quantity_of(returned->keyid), space);
}

bool Bag::exchange(Resource const *taken, Resource const *returned)
{
    if (!can_exchange(taken, returned))
        return false;
    if (taken && returned && taken->keyid == returned->keyid)
        return true;
    // Allocate the incoming stack first so an allocation failure also preserves the old bag.
    if (returned)
        ++quantities_[returned->keyid];
    if (taken)
        remove(*taken, 1);
    if (returned)
        total_weight_ += returned->weight;
    return true;
}

std::unordered_map<std::uint32_t, std::uint32_t> const &Bag::quantities() const
{
    return quantities_;
}

std::uint32_t Bag::total_weight() const
{
    return total_weight_;
}

std::uint32_t Bag::max_weight() const
{
    return max_weight_;
}

} // namespace lc1::game
