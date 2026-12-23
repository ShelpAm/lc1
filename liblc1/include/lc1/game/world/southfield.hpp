#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

namespace lc1 {

// Calendar hours are continuous across midnight. Stock and cash live in the actors' bags.
struct Southfield {
    std::uint32_t merchant, host, traveller, farmer;
    double hour;
    std::uint32_t guest = 0;
    double checkout = 0;

    bool market_open() const
    {
        auto const time = std::fmod(hour, 24.);
        return time >= 8 && time < 18;
    }
};

inline constexpr unsigned bed_price = 2;
inline constexpr unsigned meal_price = 3;
enum class ServicePoint { Market, Counter, Bed };
enum class ServiceResult { None, Done, Unavailable, Refused, Funds, Stock, Capacity, Occupied };

struct ServiceView {
    ServicePoint point;
    unsigned stock;
    unsigned price;
    unsigned coins;
    unsigned grain;
    bool open;
    bool occupied;
    bool mine;
    bool sleeping;
    ServiceResult result;
    unsigned wood_stock = 0;
    unsigned wood_held = 0;
};

} // namespace lc1
