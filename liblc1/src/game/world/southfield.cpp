#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/continent/village.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace lc1 {
namespace {
using namespace game;

unsigned grain_price(Character const &merchant)
{
    return merchant.bag().quantity_of(grain.keyid) <= 1 ? 3U : 2U;
}

bool available(Character const &actor)
{
    return actor.can_act() && !actor.party()->has_captive(actor.id());
}

bool can_deal(GameWorld const &world, Character const &customer, Character const &vendor)
{
    auto const faction = vendor.party()->faction();
    return &customer != &vendor && available(customer) && available(vendor) &&
           vendor.ai_controller() && !world.relations().wanted(customer.id().value, faction) &&
           world.relations().relation(customer.party()->faction(), faction).opinion > -50 &&
           !world.is_hostile(customer, vendor) && !world.is_hostile(vendor, customer);
}

} // namespace

// Stage both bags before committing a purchase, including the change in carried weight.
ServiceResult purchase(Character &buyer, Character &seller, unsigned price,
                       ResourceDefinition const *goods, unsigned quantity)
{
    auto from = buyer.bag(), to = seller.bag();
    if (!from.remove(moneta, price))
        return ServiceResult::Funds;
    if (goods && !to.remove(*goods, quantity))
        return ServiceResult::Stock;
    if ((goods && !from.add(*goods, quantity)) || !to.add(moneta, price))
        return ServiceResult::Capacity;
    buyer.bag() = std::move(from);
    seller.bag() = std::move(to);
    return ServiceResult::Done;
}

namespace {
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

void GameWorld::settle_market_visits()
{
    // Controllers only signal an arrival. Resolve competing purchases in
    // stable order after movement and hits, never on a worker.
    for (auto id : traders_) {
        auto &trader = character(id);
        auto *route = dynamic_cast<PatrolAiCharacterController *>(trader.controller());
        if (!route)
            continue;
        auto const visit = route->take_market_visit();
        if (!visit)
            continue;
        auto const it = characters_.find(visit->market);
        if (it == characters_.end())
            continue;
        auto &vendor = *it->second;
        if (glm::distance(trader.position(), vendor.position()) > 4.F ||
            !can_deal(*this, trader, vendor))
            continue;
        // A courier carries a report only after meeting its witness. Copy the latest
        // news each way without invalidating iterators while adding a new witness.
        if (campaign_) {
            auto &state = *campaign_;
            for (auto &[_, player] : players_) {
                auto subject = player.character->id().value;
                auto relay = [&](unsigned from, unsigned to) {
                    auto found = std::ranges::find_if(state.reports, [&](auto &r) {
                        return r.witness == from && r.subject == subject && r.camp;
                    });
                    if (found == state.reports.end())
                        return;
                    auto news = *found;
                    auto &recipient = state.remember(to, subject);
                    if (!recipient.camp || recipient.hour < news.hour) {
                        recipient.camp = news.camp;
                        recipient.hour = news.hour;
                        ++recipient.trust;
                    }
                };
                relay(visit->market, id.value);
                relay(id.value, visit->market);
            }
        }
        auto price = grain_price(vendor);
        if (campaign_) {
            auto &markets = campaign_->markets;
            auto market = std::ranges::find(markets, visit->market, &Holding::vendor);
            if (market != markets.end())
                price = market->price(vendor.bag().quantity_of(game::grain.keyid)) -
                        unsigned(visit->sell_grain);
        }
        if (visit->sell_grain)
            purchase(vendor, trader, price, &game::grain);
        else
            purchase(trader, vendor, price, &game::grain);
    }
}

void GameWorld::record_robbery(Character const &attacker, Character const &victim)
{
    auto &v = *southfield_;
    // The trader may be travelling alone, or leading the guard who lost the coin.
    auto trader = victim.id();
    if (!std::ranges::contains(traders_, trader)) {
        auto leader = victim.party()->leader();
        if (!leader || !std::ranges::contains(traders_, *leader))
            return;
        trader = *leader;
    }
    auto &merchant = character(trader);
    auto *route = dynamic_cast<PatrolAiCharacterController *>(merchant.controller());
    if (!route || !std::ranges::contains(route->path(), v.merchant, &Waypoint::market) ||
        glm::distance(merchant.position(), victim.position()) > 16.F)
        return;

    // One notice per ambush. The first robber is the named target.
    auto &events = v.robberies.value();
    auto const gang = attacker.party()->keyid();
    auto pos = victim.position();
    auto event = std::ranges::find_if(events, [&](auto const &r) {
        return r.gang == gang && r.trader == trader.value && !r.victor && !r.heard_by(v.host) &&
               local_hour_ - r.hour < 1;
    });
    if (event == events.end()) {
        events.push_back({trader.value, attacker.id().value, gang, pos.x, pos.z, local_hour_});
        event = std::prev(events.end());
    }
    else
        ++event->stolen;

    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    auto const center = glm::vec2{pos.x, pos.z};
    for (auto *w : characters_in({center - 16.F, center + 16.F})) {
        if (!available(*w) || w->party() == attacker.party() || w->debug_flying())
            continue;
        auto offset = pos - w->position();
        if (w != &victim &&
            (glm::length(offset) > 16.F ||
             (w->party() != victim.party() && glm::dot(w->body_heading(), offset) < 0) ||
             collision.segment_blocked(w->eye_position(), victim.eye_position(), 0) ||
             collision.segment_blocked(w->eye_position(), attacker.eye_position(), 0)))
            continue;
        auto &accounts = event->accounts.value();
        auto known = std::ranges::find(accounts, w->id().value, &RobberyAccount::person);
        if (known == accounts.end()) {
            // A later onlooker cannot identify a robber they never saw.
            if (attacker.id().value != event->raider)
                continue;
            accounts.push_back({w->id().value, w->id().value, 1});
            if (w->id().value == v.host)
                event->arrival = local_hour_;
        }
        else
            ++known->stolen;
    }
    if (!event->heard_by(trader.value))
        return;
    // Resume the homeward leg once combat releases the trader. Keep the authored
    // path, avoiding the outbound stops that would send a survivor back into danger.
    auto path = route->path();
    auto market = std::ranges::find(path, v.merchant, &Waypoint::market);
    auto home = market;
    while (home != path.begin() &&
           !attacker.party()->raid_zone()->contains(std::prev(home)->position))
        --home;
    if (home != path.begin() && route->target() < std::size_t(home - path.begin()))
        route->resume_at(home - path.begin(), 0);
}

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
    std::erase_if(v.robberies.value(), [&](auto const &r) {
        if (!r.heard_by(v.host))
            return v.hour >= r.hour + 24;
        return v.hour >= r.arrival + 24 &&
               (r.paid || !r.victor || !std::ranges::any_of(players_, [&](auto const &p) {
                    return p.second.character->party()->keyid() == r.victor;
                }));
    });

    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    auto can_speak = [&](Character const &a, Character const &b) {
        if (&a == &b ||
            glm::distance(a.position(), b.position()) >
                dialogs_.catalog().settings().start_distance ||
            !available(a) || !available(b) || a.debug_flying() || b.debug_flying() ||
            is_hostile(a, b) || is_hostile(b, a) ||
            collision.segment_blocked(a.eye_position(), b.eye_position(), 0))
            return false;
        auto const *chat = dialogs_.find(a);
        if (chat && chat->contains(b))
            return true;
        return !chat && !dialogs_.find(b) && a.ai_controller() && b.ai_controller() &&
               !a.engaged() && !b.engaged();
    };
    auto roles = {v.merchant, v.farmer, v.traveller, v.host, v.courier.value()};
    auto &quotes = v.quotes.value();
    unsigned stock = merchant.bag().quantity_of(grain.keyid), fee = 0;
    if (!stock && campaign_) {
        auto const &markets = campaign_->markets;
        auto market = std::ranges::find(markets, v.merchant, &Holding::vendor);
        if (market != markets.end() &&
            merchant.bag().quantity_of(moneta.keyid) >= market->delivery_fee())
            fee = market->delivery_fee();
    }
    auto own = std::ranges::find(quotes, v.merchant, &MarketQuote::person);
    if (own == quotes.end())
        quotes.push_back({v.merchant, stock, fee, v.hour});
    else
        *own = {v.merchant, stock, fee, v.hour};

    for (auto receiver : roles) {
        if (!receiver)
            continue;
        auto const &person = character({receiver});
        if (receiver != v.merchant) {
            auto known = std::ranges::find(quotes, receiver, &MarketQuote::person);
            MarketQuote latest{receiver, 0, 0, -1};
            for (auto const &q : quotes)
                if (q.hour > latest.hour && (known == quotes.end() || q.hour > known->hour) &&
                    can_speak(character({q.person}), person))
                    latest = {receiver, q.grain, q.fee, q.hour};
            if (latest.hour >= 0) {
                if (known == quotes.end())
                    quotes.push_back(latest);
                else
                    *known = latest;
            }
        }
        for (auto &r : v.robberies.value()) {
            auto &accounts = r.accounts.value();
            auto known = std::ranges::find(accounts, receiver, &RobberyAccount::person);
            if (known == accounts.end()) {
                auto from = std::ranges::find_if(accounts, [&](auto const &a) {
                    return can_speak(character({a.person}), person);
                });
                if (from == accounts.end())
                    continue;
                accounts.push_back({receiver, from->person, from->stolen, from->resolved});
                known = std::prev(accounts.end());
                if (receiver == v.host)
                    r.arrival = v.hour;
            }
            // Defeating a robber settles credit immediately, but the outcome is
            // not public until someone brings that information back too.
            if (r.victor && !known->resolved) {
                auto finisher = r.finisher.value();
                known->resolved = receiver == finisher ||
                                  (finisher && can_speak(character({finisher}), person)) ||
                                  std::ranges::any_of(accounts, [&](auto const &a) {
                                      return a.resolved && can_speak(character({a.person}), person);
                                  });
            }
        }
    }
}

DialogBulletin GameWorld::bulletin(Bulletin topic, Character const &speaker,
                                   Character const &listener) const
{
    auto const &v = *southfield_;
    DialogBulletin result{topic, std::nullopt, 0};
    auto const &quotes = v.quotes.value();
    auto quote = std::ranges::find(quotes, speaker.id().value, &MarketQuote::person);
    if (quote != quotes.end()) {
        result.grain = quote->grain;
        result.delivery_fee = quote->fee;
    }
    auto const party = listener.party()->keyid();
    for (auto const &r : v.robberies.value() | std::views::reverse) {
        auto const *account = r.heard_by(speaker.id().value);
        if (!account)
            continue;
        auto const &raider = character({r.raider});
        bool const earned = r.payable(party, v.host);
        bool const wanted = !account->resolved && raider.party() != listener.party();
        if (topic == Bulletin::Jobs && !earned && (!wanted || result.incident))
            continue;
        result.incident = DialogBulletin::Incident{
            {r.trader},
            {r.raider},
            character({r.trader}).name(),
            raider.name(),
            r.x,
            r.z,
            static_cast<unsigned>(std::round((v.hour - r.hour) * 60)),
            account->stolen,
            wanted || earned ? Robbery::bounty : 0,
            earned,
            {account->source},
            account->source ? character({account->source}).name() : std::string{}};
        if (topic == Bulletin::News || earned)
            break;
    }
    return result;
}

void GameWorld::visit_southfield(WorldPlayer &player, float delta_seconds)
{
    auto &v = *southfield_;
    auto &actor = *player.character;
    auto const pos = actor.position();
    auto const previous = player.service;
    player.service.reset();
    if (!available(actor) || actor.debug_flying() || player.pruning)
        return;
    auto const *dialog = dialogs_.find(actor);
    ServicePoint point;
    auto action = DialogAction::None;
    if (dialog) {
        if (dialog->talker() != &actor || player.controls.interact)
            return;
        auto const target = dialog->target()->id().value;
        if (target == v.merchant)
            point = ServicePoint::Market;
        else if (target == v.host)
            point = ServicePoint::Counter;
        else
            return;
        if (dialog->respondent() == &actor && player.controls.response_index >= 0)
            action = dialog->response_action(player.controls.response_index);
    }
    else if (glm::distance(pos, village::bedside) < 2.2F)
        point = ServicePoint::Bed;
    else
        return;

    bool const market = point == ServicePoint::Market;
    auto &vendor = character({market ? v.merchant : v.host});
    bool const open = !market || v.market_open();
    player.feedback_seconds -= delta_seconds;
    auto result = previous && previous->point == point && player.feedback_seconds > 0
                      ? previous->result
                      : ServiceResult::None;
    int const choice = player.controls.response_index;
    bool const bed = point == ServicePoint::Bed;
    if ((bed && (choice == 0 || choice == 1) && !player.controls.interact) ||
        action != DialogAction::None) {
        result = ServiceResult::Unavailable;
        bool const mine = v.guest == actor.id().value;
        if ((bed && choice == 1) ||
            (point == ServicePoint::Counter && action == DialogAction::CheckOut)) {
            if (mine) {
                v.guest = 0;
                v.checkout = 0;
                player.sleep_hit.reset();
                result = ServiceResult::Done;
            }
        }
        else if (bed) {
            if (mine && !actor.reacting_to_hit() && !actor.moving()) {
                player.sleep_hit = actor.hit_sequence();
                result = ServiceResult::Done;
            }
        }
        else if (!open || !can_deal(*this, actor, vendor) ||
                 glm::distance(pos, vendor.position()) > 4 ||
                 WorldCollision{continent_, trees_, ore_nodes_, &terrain_}.segment_blocked(
                     actor.eye_position(), vendor.eye_position(), 0))
            result = ServiceResult::Refused;
        else if (market) {
            if (action == DialogAction::BuyGrain)
                result = purchase(actor, vendor, grain_price(vendor), &grain);
            else if (action == DialogAction::SellGrain)
                result = purchase(vendor, actor, grain_price(vendor) - 1, &grain);
            else if (action == DialogAction::BuyWood)
                result = purchase(actor, vendor, 1, &wood);
            else if (action == DialogAction::SellWood)
                result = purchase(vendor, actor, 1, &wood);
        }
        else if (action == DialogAction::CollectBounty) {
            result = ServiceResult::NoBounty;
            for (auto &r : v.robberies.value() | std::views::reverse) {
                if (!r.payable(actor.party()->keyid(), v.host))
                    continue;
                result = purchase(vendor, actor, Robbery::bounty, nullptr);
                r.paid = result == ServiceResult::Done;
                if (r.paid)
                    std::ranges::find(r.accounts.value(), v.host, &RobberyAccount::person)
                        ->resolved = true;
                break;
            }
        }
        else if (action == DialogAction::BuyMeal)
            result = purchase(actor, vendor, meal_price, &meal);
        else if (action == DialogAction::RentBed)
            result = reserve(v, actor, vendor, v.hour);
        else if (action == DialogAction::TreatTraveller) {
            auto &guest = character({v.traveller});
            if (!available(guest) || &guest == &actor ||
                glm::distance(guest.position(), vendor.position()) > 7)
                result = ServiceResult::Refused;
            else if (!vendor.bag().quantity_of(meal.keyid))
                result = ServiceResult::Stock;
            else if ((result = purchase(actor, vendor, meal_price, nullptr)) == ServiceResult::Done)
                vendor.bag().remove(meal, 1);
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
                                 result,
                                 vendor.bag().quantity_of(wood.keyid),
                                 actor.bag().quantity_of(wood.keyid)};
}

double GameWorld::advance_lodging(float delta_seconds)
{
    double skipped_hours = 0;
    if (southfield_) {
        for (auto &[id, p] : players_) {
            if (!p.sleep_hit)
                continue;
            auto const &actor = *p.character;
            if (actor.hit_sequence() != *p.sleep_hit || !actor.can_act() || actor.moving() ||
                p.controls.interact || actor.id().value != southfield_->guest) {
                p.sleep_hit.reset();
                continue;
            }
            skipped_hours =
                std::clamp(southfield_->checkout - local_hour_, 0., double(delta_seconds));
            local_hour_ += skipped_hours;
            if (local_hour_ >= southfield_->checkout)
                p.sleep_hit.reset();
        }
        advance_southfield();
    }
    return skipped_hours;
}

} // namespace lc1
