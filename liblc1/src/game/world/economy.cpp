#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/recipe.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace lc1 {
using namespace game;

std::optional<TradePrice> GameWorld::local_price(Character const &vendor, Holding const &market,
                                                 ResourceDefinition const &item) const
{
    using enum Industry;
    auto const &economy = *market.economy.value();
    auto const industry = economy.industry;
    bool const town = industry == Town;
    auto const &party = parties_.at(economy.residents);
    auto const households = std::max(1U, LocalEconomy::shifts(party.members().size()));
    // Compare stock with several days' local use. Producers have lower costs than importers.
    unsigned base;
    unsigned target = households * 2;
    if (&item == &grain)
        base = market.grain_base;
    else if (&item == &meal)
        base = industry == Mill ? 2 : town ? 3 : 5;
    else if (&item == &wood)
        base = industry == Forest ? 2 : town ? 5 : 4;
    else if (&item == &pig_iron) {
        base = industry == Mine ? 3 : 6;
        // One forge can use one ingot a day regardless of the number of households.
        target = 2;
    }
    else if (&item == &sheep) {
        base = industry == Pasture ? 5 : 9;
        target = 2;
    }
    else if (&item == &wool)
        base = industry == Pasture ? 2 : 5;
    else if (&item == &cloth)
        base = town ? 3 : 6;
    else if (&item == &axe || &item == &spear) {
        base = town ? 6 : 9;
        target = 2;
    }
    else
        return std::nullopt;
    auto const stock = vendor.bag().quantity_of(item.keyid);
    if (stock == 0)
        base += 2;
    else if (stock <= target / 2)
        ++base;
    else if (stock >= target * 2)
        base = 2;
    else if (stock >= target && base > 2)
        --base;
    return TradePrice{base, base - 1};
}

void GameWorld::market_day(Character &vendor, Holding const &market, unsigned day)
{
    using enum Industry;
    auto const &economy = *market.economy.value();
    if (!vendor.can_act() || !vendor.ai_controller() || vendor.party()->has_captive(vendor.id()))
        return;
    std::vector<Character *> residents;
    for (auto id : parties_.at(economy.residents).members()) {
        auto &person = character(id);
        if (&person != &vendor && person.ai_controller() && person.can_act() &&
            !relations_.detained(id.value) &&
            glm::distance(person.position(), vendor.position()) <= 100.F)
            residents.push_back(&person);
    }
    if (residents.empty())
        return;

    // One person represents ten residents' daily work and purchases. Rotate the actual payees.
    auto const shifts = LocalEconomy::shifts(residents.size());
    auto &bag = vendor.bag();
    auto const industry = economy.industry;
    auto const town = industry == Town;
    // Give the first openings to households with the least savings.
    std::rotate(residents.begin(), residents.begin() + day * shifts % residents.size(),
                residents.end());
    auto savings = [](Character const *c) { return c->bag().quantity_of(moneta.keyid); };
    std::ranges::stable_sort(residents, {}, savings);
    unsigned workers = 0;
    for (unsigned i = 0; i < shifts; ++i) {
        auto &worker = *residents[i];
        auto const wage = LocalEconomy::basic_wage * (bag.quantity_of(moneta.keyid) > 32 ? 2 : 1);
        if (purchase(vendor, worker, wage, nullptr) == ServiceResult::Done)
            ++workers;
    }
    // If the shop cannot front even one wage, a household can commission
    // a harvest directly. Its payment goes to the worker, and its first sack
    // goes straight to the household instead of entering the stall's stock.
    Character *prepaid = nullptr;
    if (!workers && residents.size() > 1 && !bag.quantity_of(grain.keyid) &&
        !bag.quantity_of(meal.keyid) &&
        purchase(*residents.back(), *residents.front(), LocalEconomy::basic_wage, nullptr) ==
            ServiceResult::Done) {
        workers = 1;
        prepaid = residents.back();
    }
    auto produce = [&](ResourceDefinition const &product, unsigned units, unsigned limit) {
        auto const stock = bag.quantity_of(product.keyid);
        if (stock < limit)
            bag.add(product, std::min(units, limit - stock));
    };
    if (workers) {
        produce(grain, std::min(economy.land, 3 * workers) - (prepaid ? 1U : 0U), town ? 12U : 24U);
        if (industry == Forest)
            produce(wood, workers + 1, 12);
        if (industry == Mine)
            produce(pig_iron, workers, 8);
        if (industry == Pasture) {
            produce(sheep, 1, 3);
            produce(wool, std::min(workers, bag.quantity_of(sheep.keyid)), 8);
        }
        static Recipe const cook{{{&grain, 1}}, {{&meal, 2}}};
        static Recipe const butcher{{{&sheep, 1}}, {{&meal, 8}}};
        static Recipe const weave{{{&wool, 1}}, {{&cloth, 1}}};
        static Recipe const tools{{{&wood, 1}, {&pig_iron, 1}}, {{&axe, 1}}};
        static Recipe const arms{{{&wood, 1}, {&pig_iron, 1}}, {{&spear, 1}}};
        if (!town && day % 3 == 0)
            bag.remove(axe, 1);
        if (town) {
            // A town keeps one breeding animal, surplus livestock goes to the kitchen.
            if (bag.quantity_of(sheep.keyid) && !bag.quantity_of(wool.keyid))
                produce(wool, 1, 1);
            if (bag.quantity_of(sheep.keyid) > 1 && bag.quantity_of(meal.keyid) <= 12)
                craft(bag, butcher);
            for (unsigned i = 0; i < workers && bag.quantity_of(cloth.keyid) < 8; ++i)
                if (!craft(bag, weave))
                    break;
            // Workshops also use timber as fuel.
            if (bag.quantity_of(wood.keyid) > 3)
                bag.remove(wood, 1);
            auto const axes = bag.quantity_of(axe.keyid), spears = bag.quantity_of(spear.keyid);
            if (std::min(axes, spears) < 3)
                craft(bag, axes <= spears ? tools : arms);
        }
        if (town || industry == Mill)
            for (unsigned i = 0; i < workers && bag.quantity_of(meal.keyid) < 16; ++i)
                if (!craft(bag, cook))
                    break;
    }

    // Households with savings continue to buy from a shop that cannot afford to hire.
    std::ranges::stable_sort(residents, std::greater{}, savings);
    if (prepaid)
        std::erase(residents, prepaid);
    auto const meals = shifts - (prepaid ? 1U : 0U);
    for (unsigned i = 0; i < meals; ++i) {
        auto &customer = *residents[i];
        auto consume = [&](ResourceDefinition const &product) {
            auto const price = local_price(vendor, market, product)->buy;
            if (purchase(customer, vendor, price, &product) != ServiceResult::Done)
                return false;
            customer.bag().remove(product, 1);
            return true;
        };

        // Household fuel, worn clothing and tools, and the watch's equipment.
        static constexpr std::array supplies{&wood, &cloth, &axe, &spear};
        auto const &need = *supplies[(day + i) % supplies.size()];
        if (bag.quantity_of(need.keyid) && (!town || bag.quantity_of(need.keyid) > 3))
            consume(need);
        if (!consume(meal))
            consume(grain);
    }
}
} // namespace lc1
