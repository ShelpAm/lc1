#pragma once
#include "lc1/game/world/horse.hpp"
#include <algorithm>
#include <vector>

namespace lc1 {
struct Holding {
    unsigned vendor, owner, fields, harvest;
    double hours;
    unsigned grain_base = 2;

    unsigned price(unsigned stock) const { return grain_base + (stock <= 1); }

    unsigned delivery_fee() const { return 3 * grain_base + 1; }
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

struct Campaign {
    double hour;
    std::vector<Holding> markets;
    std::vector<Outpost> camps;
    std::vector<Report> reports;
    std::vector<Casualty> wounded;
    std::vector<Horse> horses;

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
} // namespace lc1
