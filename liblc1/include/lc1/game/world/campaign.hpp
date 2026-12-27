#pragma once
#include "lc1/game/player/action-feedback.hpp"
#include "lc1/game/resources/resource.hpp"
#include "lc1/game/world/horse.hpp"
#include <algorithm>
#include <cstddef>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <string>
#include <vector>

namespace lc1 {
struct MaterialTrade {
    unsigned item, quantity, buy, sell;
};

enum class Industry { Farm, Mill, Pasture, Forest, Mine, Town };

struct LocalEconomy {
    Industry industry;
    unsigned land, residents; // Productive plots and the local residents' Party.

    static constexpr unsigned basic_wage = 2;

    static constexpr unsigned shifts(std::size_t population)
    {
        return static_cast<unsigned>((population + 9) / 10);
    }
};

struct BidObservation {
    unsigned price;
    double hour;
};

// Opening quotes are estimates. Visiting the buyer replaces them with first-hand news.
struct CaravanBid {
    unsigned buyer, item, quantity, price;
    rfl::DefaultVal<std::optional<BidObservation>> observed{};
};

struct Shipment {
    unsigned item, quantity, cost, lots;
};

struct Caravan {
    static constexpr unsigned return_order = 3;
    unsigned max_lots;
    std::vector<CaravanBid> bids;
    rfl::DefaultVal<std::optional<Shipment>> cargo{};
    rfl::DefaultVal<std::optional<Shipment>> backhaul{};
};

struct Holding {
    static constexpr unsigned land_price = 15;
    static constexpr unsigned wood_per_field = 2;
    static constexpr unsigned delivery_quantity = 3;

    unsigned vendor, owner, fields, harvest;
    double hours;
    unsigned grain_base = 2;
    rfl::DefaultVal<std::string> sign{};
    rfl::DefaultVal<std::vector<MaterialTrade>> materials{};
    rfl::DefaultVal<std::optional<LocalEconomy>> economy{};

    unsigned price(unsigned stock) const { return grain_base + (stock <= 1); }

    unsigned delivery_fee() const { return delivery_quantity * grain_base + 1; }

    unsigned delivery_offer(unsigned stock, unsigned funds) const
    {
        return !stock && funds >= delivery_fee() ? delivery_fee() : 0;
    }
};

struct Outpost {
    unsigned party, ruler, contractor, reward;
    double hours;
};

struct Report {
    unsigned witness, subject, camp;
    int trust;
    double hour;
};

struct Casualty {
    unsigned person, captor;
    double hours;
};

enum class QuestKind { Bounty, Delivery, Farm };

enum class QuestStage {
    Accepted,
    Cleared,
    Secured,
    Raided,
    Lost,
    Paid,
    Shortage,
    Delivered,
    Restocked,
    Purchased,
    Expanded,
    Heard
};

struct QuestNote {
    QuestStage stage;
    double hour;
};

struct Quest {
    unsigned actor;
    QuestKind kind;
    unsigned target, reward; // Outpost party for bounties, market vendor otherwise.
    std::vector<QuestNote> notes;
    unsigned issuer = 0; // Merchant responsible for this bounty, including after payment.

    bool closed() const;
};

struct Campaign {
    static constexpr unsigned horse_price = 8;
    static constexpr unsigned ransom_fee = 6;
    static constexpr unsigned max_escape_cost = 5;

    double hour;
    std::vector<Holding> markets;
    std::vector<Outpost> camps;
    std::vector<Report> reports;
    std::vector<Casualty> wounded;
    std::vector<Horse> horses;
    rfl::DefaultVal<std::vector<Quest>> journal{};

    Quest *latest_quest(unsigned actor, QuestKind kind, unsigned target);

    Holding const *market(unsigned vendor) const
    {
        auto it = std::ranges::find(markets, vendor, &Holding::vendor);
        return it == markets.end() ? nullptr : &*it;
    }

    Horse const *horse_for(unsigned owner) const
    {
        auto it = std::ranges::find(horses, owner, &Horse::owner);
        return it == horses.end() ? nullptr : &*it;
    }

    unsigned equipment_price(unsigned vendor, unsigned customer) const
    {
        auto it = std::ranges::find_if(
            reports, [&](auto &r) { return r.witness == vendor && r.subject == customer; });
        return it != reports.end() && it->trust >= 5 ? 5U : 6U;
    }

    Report &remember(unsigned witness, unsigned subject)
    {
        auto it = std::ranges::find_if(
            reports, [&](auto &r) { return r.witness == witness && r.subject == subject; });
        if (it != reports.end())
            return *it;
        return reports.emplace_back(witness, subject, 0, 0, hour);
    }
};

// Per-player offers are recomputed from live state when a command arrives.
struct TradePrice {
    unsigned buy, sell;
    unsigned quantity = 1;
};

struct MarketView {
    unsigned vendor{};
    bool accessible{}, buy_horse{}, buy_land{}, expand{};
    unsigned fields{}, harvest{}, delivery{};

    struct Item {
        unsigned id, held, stock;
        TradePrice price;
    };

    std::vector<Item> items;

    struct Sign {
        glm::vec3 base;
        unsigned featured;
        bool open;
    };

    std::optional<Sign> sign;
};

struct OutpostView {
    unsigned party{}, ruler{}, defenders{}, reward{};
    glm::vec2 center{};
    bool accepted{};
    ActionResult claim = ActionResult::Unavailable;
};

struct CampaignPerson {
    unsigned id{};
    bool wounded{}, capture{}, tend{}, supply{};
    std::optional<Report> report{};
    std::vector<game::ResourceStack> items;
};

struct CampaignView {
    bool escape{}, ride{};
    std::vector<MarketView> markets;
    std::vector<OutpostView> camps;
    std::vector<unsigned> ransoms;
    std::vector<CampaignPerson> nearby;
};
} // namespace lc1
