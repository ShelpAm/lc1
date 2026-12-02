#pragma once

#include "lc1/game/resources/resource.hpp"

#include <unordered_map>

namespace lc1::game {

inline constexpr std::uint32_t default_bag_capacity = 20000; // Grams.

class Bag {
  public:
    explicit Bag(std::uint32_t max_weight);

    // Weights and capacity are in grams. An entry stores only its keyid and quantity, so the
    // definition is borrowed for the call, not for the entry's lifetime. Definitions sharing a
    // keyid must agree on weight, because removal weighs what the caller passes. Returns false
    // for insufficient capacity.
    bool add(Resource const &resource, std::uint32_t quantity);

    bool remove(Resource const &resource, std::uint32_t quantity);

    // Take one item out before returning one. Either side can be empty.
    bool can_exchange(Resource const *taken, Resource const *returned) const;
    bool exchange(Resource const *taken, Resource const *returned);

    std::uint32_t quantity_of(std::uint32_t keyid) const;

    // Nonempty entries, keyid to quantity, in unspecified order.
    std::unordered_map<std::uint32_t, std::uint32_t> const &quantities() const;

    std::uint32_t total_weight() const;

    std::uint32_t max_weight() const;

  private:
    std::unordered_map<std::uint32_t, std::uint32_t> quantities_;
    std::uint32_t total_weight_ = 0; // gram(s)
    std::uint32_t max_weight_;
};

} // namespace lc1::game
