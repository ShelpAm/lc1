#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <queue>
#include <ranges>

namespace lc1 {
namespace {
using namespace game;

struct Leg {
    float distance;
    Road const *road;
};

// A route is a sequence of actual entrances. Crossing polylines are not junctions.
std::map<LocationId, Leg> routes_from(Continent const &map, LocationId source)
{
    using Entry = std::pair<float, LocationId>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> pending;
    std::map<LocationId, Leg> routes{{source, {0, nullptr}}};
    pending.emplace(0, source);
    while (!pending.empty()) {
        auto const [distance, here] = pending.top();
        pending.pop();
        if (distance > routes.at(here).distance)
            continue;
        for (auto id : map.roads_from(here)) {
            auto const *road = map.road(id);
            auto const next = road->from == here ? road->to : road->from;
            float const cost = distance + road->length();
            auto found = routes.find(next);
            if (found != routes.end() && found->second.distance <= cost)
                continue;
            routes[next] = {cost, road};
            pending.emplace(cost, next);
        }
    }
    return routes;
}

// Each lot swaps money for goods. Only the net increase needs free space.
unsigned affordable_lots(Bag const &buyer, Bag const &seller, ResourceDefinition const &item,
                         unsigned quantity, unsigned price, unsigned reserve = 0)
{
    auto const goods = std::uint64_t{item.weight} * quantity;
    auto const coins = std::uint64_t{moneta.weight} * price;
    unsigned lots = std::min(buyer.quantity_of(moneta.keyid) / price,
                             seller.quantity_of(item.keyid) / quantity);
    if (goods != coins) {
        auto const &gaining = goods > coins ? buyer : seller;
        auto const gain = goods > coins ? goods - coins : coins - goods;
        auto free = gaining.max_weight() - gaining.total_weight();
        if (goods > coins)
            free -= std::min(free, reserve);
        lots = std::min(lots, static_cast<unsigned>(free / gain));
    }
    return lots;
}

// Entrance-to-entrance roads are already cleared by Continent. The last few metres
// depend on the location of the stall and the current world geometry.
std::vector<Waypoint> itinerary(Waypoint home, Location const &source, Location const &destination,
                                std::span<Road const *const> roads, Character const &buyer,
                                Character const &trader, float radius,
                                WorldCollision const &collision)
{
    auto const pos = buyer.position();
    auto const gate = destination.entrance;
    glm::vec3 const entrance{gate.x, 0, gate.y};
    if (!collision.can_stand(entrance, trader.half_width(), trader.height()))
        return {};
    glm::vec2 const offset = glm::vec2{pos.x, pos.z} - gate;
    auto const distance = glm::length(offset);
    auto const approach = distance > 2.F ? offset * (1.F - 2.F / distance) : glm::vec2{};
    auto const reached = collision.move(entrance, approach, trader.half_width(), trader.height());
    if (glm::distance(reached, pos) + radius > 4.F ||
        collision.segment_blocked(reached + glm::vec3{0, trader.body().eye_height, 0},
                                  buyer.eye_position(), 0))
        return {};

    std::vector<Waypoint> trip{home, {{source.entrance.x, 0, source.entrance.y}}};
    auto here = source.id;
    for (auto const *road : roads | std::views::reverse) {
        auto const &points = road->points;
        bool const forward = road->from == here;
        for (std::size_t i = 1; i < points.size(); ++i) {
            auto const p = points[forward ? i : points.size() - 1 - i];
            trip.push_back({{p.x, 0, p.y}});
        }
        here = forward ? road->to : road->from;
    }
    auto const outbound = trip.size();
    trip.push_back({reached, home.wait_seconds, false, buyer.id().value});
    for (std::size_t i = outbound; i > 1; --i)
        trip.push_back(trip[i - 1]);
    return trip;
}
} // namespace

void GameWorld::trade_caravan(Character &trader, Character &vendor,
                              PatrolAiCharacterController &route, Caravan &caravan)
{
    auto const home = route.path().front();
    auto &cargo = caravan.cargo.value();
    auto &returning = caravan.backhaul.value();
    for (auto *freight : {&cargo, &returning}) {
        if (auto &load = *freight; load) {
            load->lots =
                std::min(load->lots, trader.bag().quantity_of(load->item) / load->quantity);
            if (!load->lots)
                load.reset();
        }
    }

    bool const at_home = vendor.id().value == home.market;
    // After a journey, spend earnings beyond working capital on stabling, repairs and board.
    // The settlement receives the coins. A waiting merchant has no journey expenses.
    auto const *market = campaign_ ? campaign_->market(vendor.id().value) : nullptr;
    auto const *economy = market && market->economy.value() ? &*market->economy.value() : nullptr;
    if (economy && std::ranges::any_of(route.path(), [&](auto const &point) {
            return point.market && point.market != home.market;
        })) {
        auto const cash = trader.bag().quantity_of(game::moneta.keyid);
        constexpr unsigned working_capital = 60;
        if (cash > working_capital)
            purchase(trader, vendor, cash - working_capital, nullptr);
    }

    // Old news is no longer a reason to blacklist a market. Revisit on the original
    // estimate, without reading another settlement's current stock or purse.
    auto expected = [&](CaravanBid const &bid) {
        auto const &recent = bid.observed.value();
        return recent && local_hour_ - recent->hour < 72 ? recent->price : bid.price;
    };
    auto &delivery = at_home ? returning : cargo;
    auto ask = [&](CaravanBid const &bid) {
        auto const price = trade_price(trader, vendor, *game::find_resource(bid.item));
        return price && price->quantity == bid.quantity ? price->sell : 0U;
    };
    auto const matching = std::ranges::find_if(caravan.bids, [&](auto const &offer) {
        return delivery && offer.buyer == vendor.id().value && offer.item == delivery->item &&
               offer.quantity == delivery->quantity;
    });
    auto const bid_price = matching == caravan.bids.end() ? 0 : ask(*matching);
    // Set aside tomorrow's wages and enough room for the next harvest.
    auto const shifts =
        economy ? LocalEconomy::shifts(parties_.at(economy->residents).members().size()) : 0U;
    auto const payroll = LocalEconomy::basic_wage * shifts;
    auto const harvest = economy ? std::min(economy->land, 3 * shifts) * game::grain.weight : 0U;
    auto unload = [&](std::optional<Shipment> &load, unsigned proceeds) {
        if (!load || !proceeds)
            return;
        auto const &item = *game::find_resource(load->item);
        auto const purse = vendor.bag().quantity_of(game::moneta.keyid);
        auto const lots = std::min(
            {load->lots, (purse - std::min(purse, payroll)) / proceeds,
             affordable_lots(vendor.bag(), trader.bag(), item, load->quantity, proceeds, harvest)});
        if (lots && purchase(vendor, trader, lots * proceeds, &item, lots * load->quantity) ==
                        ServiceResult::Done) {
            load->lots -= lots;
            if (!load->lots)
                load.reset();
        }
    };
    auto const accepted = delivery && bid_price > delivery->cost ? bid_price : 0U;
    unload(delivery, accepted);

    if (!at_home && !returning) {
        // A partially filled order frees space for return goods. Paying the workshop
        // can give it the cash to take more of the delivery at the agreed price.
        unsigned const space = caravan.max_lots - (cargo ? cargo->lots : 0);
        Shipment best{};
        std::uint64_t profit = 0;
        for (auto const &order : caravan.bids) {
            if (order.buyer != home.market || (cargo && cargo->item == order.item))
                continue;
            auto const &item = *game::find_resource(order.item);
            auto const local = trade_price(trader, vendor, item);
            auto const offer = expected(order);
            if (!local || local->quantity != order.quantity || local->buy >= offer)
                continue;
            auto const lots = std::min(
                {space, Caravan::return_order,
                 affordable_lots(trader.bag(), vendor.bag(), item, order.quantity, local->buy)});
            auto const net = std::uint64_t{offer - local->buy} * lots;
            if (net > profit) {
                best = {order.item, order.quantity, local->buy, lots};
                profit = net;
            }
        }
        if (profit &&
            purchase(trader, vendor, best.cost * best.lots, game::find_resource(best.item),
                     best.quantity * best.lots) == ServiceResult::Done) {
            returning = best;
            unload(cargo, accepted);
        }
    }

    for (auto &order : caravan.bids) {
        if (order.buyer != vendor.id().value)
            continue;
        unsigned value = ask(order);
        if (delivery && order.item == delivery->item)
            value = 0;
        // Record a home order only for goods the market needs and can pay for.
        if (at_home && economy &&
            (vendor.bag().quantity_of(game::moneta.keyid) / Caravan::return_order < value ||
             vendor.bag().quantity_of(order.item) / order.quantity >= Caravan::return_order))
            value = 0;
        order.observed = BidObservation{value, local_hour_};
    }

    if (!at_home)
        return;
    // Unpaid return goods still occupy space. A new order can fund the
    // home buyer without discarding the old load or counting it twice.
    auto room = caravan.max_lots - (returning ? returning->lots : 0);
    // Keep some room for firm home orders. Even when a buyer cannot pay
    // for the first sack, the merchant can buy finished goods and then unload.
    if (economy && !returning && std::ranges::any_of(caravan.bids, [&](auto const &order) {
            return order.buyer == home.market && expected(order);
        }))
        room -= room / 2;

    struct Choice {
        double score = 0;
        Shipment load{};
        Character *hire = nullptr;
        std::vector<Waypoint> trip;
    } best;

    glm::vec2 const origin{home.position.x, home.position.z};
    auto const *source = continent_.location_at(origin);
    auto const routes = routes_from(continent_, source->id);
    auto &party = *trader.party();
    auto const escorts = std::ranges::count_if(party.members(), [&](CharacterId id) {
        auto const &guard = character(id);
        return guard.can_act() && guard.companion_order() == CompanionOrder::Follow &&
               glm::distance(trader.position(), guard.position()) <= 6.F;
    });
    WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
    auto const coins = trader.bag().quantity_of(game::moneta.keyid);
    auto const nearby = characters_in({origin - 6.F, origin + 6.F});
    for (auto const &bid : caravan.bids) {
        if (bid.buyer == home.market || (returning && returning->item == bid.item) ||
            (cargo && (cargo->item != bid.item || cargo->quantity != bid.quantity)))
            continue;
        auto const &item = *game::find_resource(bid.item);
        auto const price = trade_price(trader, vendor, item);
        if (!cargo && (!price || price->quantity != bid.quantity))
            continue;
        auto const cost = cargo ? cargo->cost : price->buy;
        auto const offer = expected(bid);
        if (offer <= cost)
            continue;
        auto const lots = cargo ? cargo->lots
                                : std::min(room, affordable_lots(trader.bag(), vendor.bag(), item,
                                                                 bid.quantity, cost));
        if (!lots)
            continue;
        auto const &buyer = character({bid.buyer});
        auto const pos = buyer.position();
        auto const *destination = continent_.location_at({pos.x, pos.z});
        if (!destination || destination == source || !routes.contains(destination->id))
            continue;

        // Walk the predecessor tree backwards, retaining the original bends and direction.
        std::vector<Road const *> roads;
        for (auto here = destination->id; here != source->id;) {
            auto const *road = routes.at(here).road;
            roads.push_back(road);
            here = road->from == here ? road->to : road->from;
        }
        std::ptrdiff_t danger = 0;
        if (campaign_)
            for (auto const &camp : campaign_->camps) {
                auto const &gang = parties_.at(camp.party);
                auto const status = relations_.relation(gang.faction(), party.faction()).status;
                if (camp.ruler || gang.faction() == party.faction() ||
                    status == DiplomaticStatus::Truce || status == DiplomaticStatus::Alliance)
                    continue;
                auto const &zone = *gang.raid_zone();
                if (!std::ranges::any_of(roads, [&](auto road) {
                        return road->contains({zone.x, zone.z}, zone.radius);
                    }))
                    continue;
                auto active = [&](CharacterId id) { return character(id).can_act(); };
                if (gang.leader() && active(*gang.leader()))
                    ++danger;
                danger += std::ranges::count_if(gang.members(), active);
            }

        // Compare the expected margin per metre, both unassisted and with one local hire.
        // An uncovered ambush puts up to half the load's cost at risk.
        auto consider = [&](Character *hire) {
            std::uint64_t fee = 0;
            unsigned count = lots;
            if (hire) {
                auto const &terms = hire->recruitment();
                fee = std::uint64_t{terms.signing_bonus} + terms.weekly_wage;
                if (coins < fee)
                    return;
                if (!cargo)
                    count = std::min(count, static_cast<unsigned>((coins - fee) / cost));
            }
            auto const covered = escorts + (hire != nullptr);
            double const risk = danger > covered ? .5 * cost * (danger - covered) / danger : 0;
            double const margin = count * (offer - cost - risk) - fee;
            double const score = margin / routes.at(destination->id).distance;
            if (score <= best.score)
                return;

            auto trip = itinerary(home, *source, *destination, roads, buyer, trader,
                                  route.arrival_radius(), collision);
            if (trip.empty())
                return;
            best = {score, {bid.item, bid.quantity, cost, count}, hire, std::move(trip)};
        };
        consider(nullptr);
        if (danger > escorts)
            for (auto *person : nearby)
                if (person->recruitment().type == ServiceType::Mercenary &&
                    person->ai_controller() && party.can_recruit(trader, *person) &&
                    party.can_afford(trader, *person) &&
                    market_access(trader, *person, collision) == ActionResult::Done)
                    consider(person);
    }
    if (best.trip.empty()) {
        // Keep the stock when liquidation would consume the last working
        // capital. The route can be tried again when the refusal expires.
        if (cargo && economy) {
            auto const &item = *game::find_resource(cargo->item);
            auto const local = trade_price(trader, vendor, item);
            if (local && local->quantity == cargo->quantity &&
                (local->sell >= cargo->cost || coins / cargo->cost / 2 >= caravan.max_lots))
                unload(cargo, local->sell);
        }
        route.wait_for_trade(static_cast<float>(settings_.world.seconds_per_hour));
        return;
    }
    auto const &load = best.load;
    if (!cargo) {
        auto const *item = game::find_resource(load.item);
        if (purchase(trader, vendor, load.cost * load.lots, item, load.quantity * load.lots) !=
            ServiceResult::Done) {
            route.wait_for_trade(static_cast<float>(settings_.world.seconds_per_hour));
            return;
        }
        cargo = load;
        unload(returning, accepted);
    }
    if (best.hire)
        party.recruit(trader, *best.hire);
    route.depart(std::move(best.trip));
}
} // namespace lc1
