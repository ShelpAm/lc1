#pragma once

#include "lc1/game/player/action-feedback.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <rfl/DefaultVal.hpp>
#include <vector>

namespace lc1 {

struct RobberyAccount {
    unsigned person, source, stolen;
    bool resolved = false;
};

struct MarketQuote {
    unsigned person, grain, fee;
    double hour;
};

struct Robbery {
    unsigned trader, raider, gang;
    float x, z;
    double hour, arrival = 0;
    unsigned stolen = 1;
    unsigned victor = 0;
    bool paid = false;

    rfl::DefaultVal<std::vector<RobberyAccount>> accounts{};
    rfl::DefaultVal<unsigned> finisher{0};
    // Older saves do not distinguish winners. Keep their unpaid bounties claimable.
    rfl::DefaultVal<bool> npc_victory{false};

    RobberyAccount const *heard_by(unsigned id) const
    {
        auto const &all = accounts.value();
        auto it = std::ranges::find(all, id, &RobberyAccount::person);
        return it == all.end() ? nullptr : &*it;
    }

    bool payable(unsigned party, unsigned host) const
    {
        return victor == party && !paid && heard_by(host);
    }

    static constexpr unsigned bounty = 5;
};

// Calendar hours are continuous across midnight. Stock and cash live in the actors' bags.
struct Southfield {
    std::uint32_t merchant, host, traveller, farmer;
    double hour;
    std::uint32_t guest = 0;
    double checkout = 0;
    rfl::DefaultVal<std::vector<Robbery>> robberies{};

    rfl::DefaultVal<unsigned> courier{0};
    rfl::DefaultVal<std::vector<MarketQuote>> quotes{};

    MarketQuote const *quote(unsigned person) const
    {
        auto const &all = quotes.value();
        auto it = std::ranges::find(all, person, &MarketQuote::person);
        return it == all.end() ? nullptr : &*it;
    }

    static bool market_open(double hour)
    {
        auto const time = std::fmod(hour, 24.);
        return time >= 8 && time < 18;
    }
};

inline constexpr unsigned bed_price = 2;
inline constexpr unsigned meal_price = 3;
enum class Greeting : std::uint8_t { None, Merchant, Host, Traveller, Farmer };
enum class ServicePoint { Market, Counter, Bed };
enum class ServiceResult {
    None,
    Done,
    Unavailable,
    Refused,
    Funds,
    Stock,
    Capacity,
    Occupied,
    NoBounty
};

class Character;

namespace game {
struct ResourceDefinition;
}

ActionResult trade_result(ServiceResult result);
ServiceResult purchase(Character &buyer, Character &seller, unsigned price,
                       game::ResourceDefinition const *goods, unsigned quantity = 1);

struct ServiceView {
    ServicePoint point;
    unsigned stock;
    unsigned price, buyback;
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
