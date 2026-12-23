#include "lc1/game/continent/village.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {
namespace {
using namespace game;

unsigned grain_price(Character const &merchant)
{
    return merchant.bag().quantity_of(grain.keyid) <= 1 ? 3U : 2U;
}

bool available(Character const &actor)
{
    return !actor.dead() && !actor.detained() && !actor.party()->has_captive(actor.id());
}

bool can_deal(GameWorld const &world, Character const &customer, Character const &vendor)
{
    auto const faction = vendor.party()->faction();
    return &customer != &vendor && available(customer) && available(vendor) &&
           vendor.ai_controller() && !world.relations().wanted(customer.id().value, faction) &&
           world.relations().relation(customer.party()->faction(), faction).opinion > -50 &&
           !world.is_hostile(customer, vendor) && !world.is_hostile(vendor, customer);
}

// Stage both bags before committing a purchase, including the change in carried weight.
ServiceResult purchase(Character &buyer, Character &seller, unsigned price,
                       ResourceDefinition const *goods)
{
    auto from = buyer.bag(), to = seller.bag();
    if (!from.remove(moneta, price))
        return ServiceResult::Funds;
    if (goods && !to.remove(*goods, 1))
        return ServiceResult::Stock;
    if ((goods && !from.add(*goods, 1)) || !to.add(moneta, price))
        return ServiceResult::Capacity;
    buyer.bag() = std::move(from);
    seller.bag() = std::move(to);
    return ServiceResult::Done;
}

ServiceResult reserve(Southfield &v, Character &guest, Character &host, double now)
{
    if (v.guest)
        return ServiceResult::Occupied;
    auto result = purchase(guest, host, bed_price, nullptr);
    if (result != ServiceResult::Done)
        return result;
    v.guest = guest.id().value;
    v.checkout = (std::floor((now - 8) / 24) + 1) * 24 + 8;
    return ServiceResult::Done;
}
} // namespace

void GameWorld::advance_southfield()
{
    auto &v = *southfield_;
    auto &merchant = character({v.merchant});
    auto &host = character({v.host});
    auto &traveller = character({v.traveller});
    auto &farmer = character({v.farmer});
    // Daily deliveries, procurement and arrivals are settled once, even across a rest.
    for (double day = std::floor(v.hour / 24) * 24; day <= local_hour_; day += 24) {
        auto const due = [&](int hour) { return v.hour < day + hour && day + hour <= local_hour_; };
        if (due(8)) {
            v.guest = 0;
            v.checkout = 0;
            if (farmer.ai_controller() && can_deal(*this, farmer, merchant))
                purchase(merchant, farmer, grain_price(merchant) - 1, &grain);
        }
        if (due(12) && host.ai_controller() && can_deal(*this, host, merchant) &&
            purchase(host, merchant, grain_price(merchant), &grain) == ServiceResult::Done) {
            // A 500 g sack yields two 250 g meals in the same bag.
            host.bag().remove(grain, 1);
            host.bag().add(meal, 2);
        }
        if (due(18) && traveller.ai_controller() && can_deal(*this, traveller, host)) {
            reserve(v, traveller, host, day + 18);
            if (purchase(traveller, host, meal_price, &meal) == ServiceResult::Done)
                traveller.bag().remove(meal, 1);
        }
    }
    v.hour = local_hour_;
}

void GameWorld::visit_southfield(WorldPlayer &player, float delta_seconds)
{
    auto &v = *southfield_;
    auto &actor = *player.character;
    auto const pos = actor.position();
    auto const previous = player.service;
    player.service.reset();
    if (!available(actor) || actor.debug_flying() || dialogs_.find(actor) || player.pruning)
        return;
    auto const near = [&](glm::vec3 point) { return glm::distance(pos, point) < 2.2F; };
    ServicePoint point;
    if (near(village::grain_stall))
        point = ServicePoint::Market;
    else if (near(village::counter))
        point = ServicePoint::Counter;
    else if (near(village::bedside))
        point = ServicePoint::Bed;
    else
        return;

    bool const market = point == ServicePoint::Market;
    auto &vendor = character({market ? v.merchant : v.host});
    auto const hour = std::fmod(v.hour, 24.);
    bool const open = !market || (hour >= 8 && hour < 18);
    player.feedback_seconds -= delta_seconds;
    auto result = previous && previous->point == point && player.feedback_seconds > 0
                      ? previous->result
                      : ServiceResult::None;
    int const choice = player.controls.response_index;
    if (choice >= 0 && choice < (point == ServicePoint::Counter ? 3 : 2) &&
        !player.controls.interact) {
        result = ServiceResult::Unavailable;

        bool const mine = v.guest == actor.id().value;
        bool const bed = point == ServicePoint::Bed;
        bool const checkout =
            (bed && choice == 1) || (point == ServicePoint::Counter && choice == 2);
        if (checkout && mine) {
            v.guest = 0;
            v.checkout = 0;
            player.sleep_hit.reset();
            result = ServiceResult::Done;
        }
        else if (bed && mine && choice == 0 && !actor.reacting_to_hit() && !actor.moving()) {
            player.sleep_hit = actor.hit_sequence();
            result = ServiceResult::Done;
        }
        else if (!bed && !checkout) {
            if (!open || !can_deal(*this, actor, vendor) ||
                glm::distance(pos, vendor.position()) > 4 ||
                WorldCollision{continent_, trees_, ore_nodes_, &terrain_}.segment_blocked(
                    actor.eye_position(), vendor.eye_position(), 0)) {
                result = ServiceResult::Refused;
            }
            else if (market) {
                auto const price = grain_price(vendor);
                result = choice == 0 ? purchase(actor, vendor, price, &grain)
                                     : purchase(vendor, actor, price - 1, &grain);
            }
            else
                result = choice == 0 ? purchase(actor, vendor, meal_price, &meal)
                                     : reserve(v, actor, vendor, v.hour);
        }

        player.feedback_seconds = 2;
    }
    player.service = ServiceView{point,
                                 vendor.bag().quantity_of(market ? grain.keyid : meal.keyid),
                                 market ? grain_price(vendor) : meal_price,
                                 actor.bag().quantity_of(moneta.keyid),
                                 actor.bag().quantity_of(grain.keyid),
                                 open,
                                 v.guest != 0,
                                 v.guest == actor.id().value,
                                 player.sleep_hit.has_value(),
                                 result};
}
} // namespace lc1
