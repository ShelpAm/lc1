#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <cmath>
#include <tuple>

namespace lc1 {
namespace {
// A fall or detention is temporary and does not clear a camp.
bool defending(Character const &actor)
{
    return !actor.dead() && !actor.wounded();
}

unsigned defenders(GameWorld const &world, Party const &party)
{
    auto fighting = [&](CharacterId id) {
        auto const &c = world.character(id);
        return defending(c);
    };
    return unsigned(party.leader() && fighting(*party.leader())) +
           unsigned(std::ranges::count_if(party.members(), fighting));
}

bool in_reach(Character const &actor, Character const &other, WorldCollision const &collision)
{
    return glm::distance(actor.position(), other.position()) <= 4 &&
           !collision.segment_blocked(actor.eye_position(), other.eye_position(), 0);
}

bool can_capture(Character const &actor, Character const &other)
{
    auto const &source = *other.party();
    return other.wounded() && source.raid_zone() && source.has_member(other.id()) &&
           other.ai_controller() && !source.contract(other.id()) && &source != actor.party() &&
           actor.party()->leader() == actor.id();
}

bool can_tend(Character const &actor, Character const &other)
{
    return !other.dead() && other.party() == actor.party() &&
           actor.party()->has_member(other.id()) && other.health().lost() > 0;
}

bool can_supply(Character const &actor, Character const &other)
{
    return other.can_act() && other.ai_controller() && other.party() == actor.party() &&
           actor.party()->can_manage_equipment(actor.id(), other.id(), false);
}

ActionResult mount_access(Character const &actor, Horse const &horse,
                          WorldCollision const &collision)
{
    if (horse.dead() || !actor.on_ground() || actor.debug_flying())
        return ActionResult::Unavailable;
    if (horse.rider)
        return ActionResult::Done;
    if (glm::distance(actor.position(), horse.position()) > Horse::reach ||
        collision.segment_blocked(actor.eye_position(), horse.position() + glm::vec3{0, 1, 0}, 0))
        return ActionResult::Distance;
    if (!actor.posture().upright() ||
        !collision.can_stand(horse.position(), std::max(Horse::radius, actor.half_width()),
                             actor.height() + saddle_height))
        return ActionResult::Unavailable;
    return ActionResult::Done;
}
} // namespace

std::optional<glm::vec3> GameWorld::beside_horse(Character const &actor, bool buying) const
{
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    auto const forward = actor.body_heading();
    glm::vec3 const side{-forward.z, 0, forward.x};
    auto const radius =
        buying ? Horse::radius : actor.body().half_width * actor.proportions().scale;
    auto const height = buying ? 1.8F : actor.height() - saddle_height;
    // Try both flanks before moving around the head or tail.
    for (auto d : {side, -side, side + forward, -side + forward, side - forward, -side - forward,
                   forward, -forward}) {
        auto pos = actor.position() + d * (std::abs(glm::dot(d, side)) < .5F ? 1.7F : 1.1F);
        auto floor = collision.support_below(pos + glm::vec3{0, .4F, 0}, .85F, radius);
        if (!floor)
            continue;
        pos.y = floor->height;
        if (!collision.can_stand(pos, radius, height) ||
            collision.segment_blocked(actor.eye_position(), pos + glm::vec3{0, 1, 0}, 0))
            continue;
        if (std::ranges::any_of(character_roster_, [&](auto *other) {
                return other != &actor && !other->dead() &&
                       glm::distance(other->position(), pos) < radius + other->half_width();
            }))
            continue;
        if (std::ranges::any_of(campaign_->horses, [&](auto &other) {
                return !other.rider && !other.dead() &&
                       glm::distance(pos, other.position()) < radius + Horse::radius;
            }))
            continue;
        return pos;
    }
    return {};
}

void GameWorld::campaign_hit(Character &attacker, Character &victim, float &damage)
{
    auto &state = *campaign_;
    auto const id = victim.id().value;
    if (attacker.mounted_ && glm::distance(attacker.position(), victim.position()) < 4)
        damage *= 1 + std::min(attacker.horizontal_speed(), 10.F) * .08F;
    if (damage < victim.health().current())
        return;
    if (!attacker.dead() && attacker.party() != victim.party() && is_hostile(attacker, victim)) {
        attacker.level_ = CharacterLevel{attacker.level().value() + 1};
        ++attacker.renown_;
    }
    auto const player =
        std::ranges::any_of(players_, [&](auto const &p) { return p.second.character == &victim; });
    if (victim.mounted_) {
        auto horse = std::ranges::find(state.horses, id, &Horse::rider);
        unseat(*horse, victim, false);
    }
    // A defeated raider leader stays dead. Ordinary soldiers can be taken alive.
    if (!player && (damage - victim.health().current() > 5 ||
                    (victim.party()->raid_zone() && victim.party()->leader() == victim.id())))
        return;
    damage = std::max(0.F, victim.health().current() - 1.F);
    dialogs_.interrupt(victim);
    victim.set_wounded(true);
    state.wounded.push_back({id, player ? attacker.id().value : 0U, 6});
}

ActionResult GameWorld::apply_campaign(Character &actor, SocialRequest request)
{
    using enum ActionResult;
    using enum SocialAction;
    if (!campaign_ || actor.dead() || actor.party()->has_captive(actor.id()) ||
        relations_.detained(actor.id().value))
        return Unavailable;
    auto const action = request.action;
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    if (action == Escape)
        return escape(actor, collision);
    if (actor.incapacitated())
        return Unavailable;
    if (action == Ride)
        return ride(actor, collision);
    if (action == Claim)
        return apply_outpost(actor, request, nullptr);
    if (action == Commission || action == Collect || action == Ransom) {
        Character *broker = nullptr;
        for (auto const &market : campaign_->markets) {
            auto &vendor = character({market.vendor});
            if (market_access(actor, vendor, collision) == Done) {
                broker = &vendor;
                break;
            }
        }
        if (!broker)
            return Distance;
        if (action != Ransom)
            return apply_outpost(actor, request, broker);
        if (!characters_.contains(request.target))
            return Target;
        return ransom(actor, character({request.target}), *broker);
    }
    auto const y = request.target;
    if (!characters_.contains(y) || y == actor.id().value)
        return Target;
    auto &other = character({y});
    if (action == Loot || action == Capture || action == Supply || action == Tend) {
        if (!in_reach(actor, other, collision))
            return Distance;
        return apply_nearby(actor, other, request);
    }
    auto market = std::ranges::find(campaign_->markets, y, &Holding::vendor);
    if (market == campaign_->markets.end())
        return Embargo;
    auto access = market_access(actor, other, collision);
    if (access != Done)
        return access;
    switch (action) {
    case BuyHorse:
        return buy_horse(actor, other);
    case PurchaseLand:
    case ExpandFarm:
    case Harvest:
        return manage_farm(actor, other, *market, action);
    case Deliver:
        return deliver(actor, other, *market);
    case Buy:
    case Sell: {
        auto const *item = game::find_resource(request.item);
        if (!item)
            return Target;
        return trade_result(trade(actor, other, *item, action == Buy));
    }
    default:
        return Target;
    }
}

ActionResult GameWorld::escape(Character &actor, WorldCollision const &collision)
{
    using enum ActionResult;
    auto &state = *campaign_;
    auto x = actor.id().value;
    auto &bag = actor.bag();
    auto injury = std::ranges::find(state.wounded, x, &Casualty::person);
    if (injury == state.wounded.end() || !injury->captor)
        return Unavailable;
    for (auto const &market : state.markets) {
        auto const &vendor = character({market.vendor});
        if (vendor.dead())
            continue;
        auto pos = vendor.position();
        pos.x += 2;
        auto ground = collision.ground_height({pos.x, pos.z});
        if (!ground)
            continue;
        pos.y = *ground;
        if (!collision.can_stand(pos, actor.collision_body().half_width, actor.height()))
            continue;
        auto const cost = std::min(Campaign::max_escape_cost, bag.quantity_of(game::moneta.keyid));
        if (cost && character({injury->captor}).bag().add(game::moneta, cost))
            bag.remove(game::moneta, cost);
        actor.transform_.position = pos;
        actor.recover(actor.health().maximum() * .7F);
        state.wounded.erase(injury);
        return Done;
    }
    return Unavailable;
}

ActionResult GameWorld::ride(Character &actor, WorldCollision const &collision)
{
    using enum ActionResult;
    auto &state = *campaign_;
    auto x = actor.id().value;
    auto horse = std::ranges::find(state.horses, x, &Horse::owner);
    if (horse == state.horses.end())
        return Unavailable;
    auto result = mount_access(actor, *horse, collision);
    if (result != Done)
        return result;
    if (horse->rider) {
        auto beside = beside_horse(actor, false);
        if (!beside)
            return Unavailable;
        horse->place(actor.position(), actor.body_yaw());
        horse->rider = 0;
        actor.mounted_ = nullptr;
        actor.transform_.position = *beside;
    }
    else {
        actor.transform_.position = horse->position();
        actor.set_body_yaw(horse->yaw);
        horse->rider = x;
        horse->ai = HorseAi{};
        actor.mounted_ = &mount_motion_.at(horse->id());
    }
    return Done;
}

ActionResult GameWorld::buy_horse(Character &actor, Character &vendor)
{
    using enum ActionResult;
    auto &state = *campaign_;
    auto x = actor.id().value;
    auto &bag = actor.bag();
    auto previous = std::ranges::find(state.horses, x, &Horse::owner);
    if (previous != state.horses.end() && !previous->dead())
        return Unavailable;
    if (bag.quantity_of(game::moneta.keyid) < Campaign::horse_price)
        return Funds;
    auto pos = beside_horse(actor, true);
    if (!pos)
        return Unavailable;
    auto result = purchase(actor, vendor, Campaign::horse_price, nullptr);
    if (result != ServiceResult::Done)
        return trade_result(result);
    unsigned id = 1;
    for (auto &horse : state.horses)
        id = std::max(id, horse.keyid + 1);
    if (previous != state.horses.end())
        previous->owner = 0;
    state.horses.push_back({id, x, 0, pos->x, pos->y, pos->z, actor.body_yaw()});
    add_mount_motion(state.horses.back());
    return Done;
}

ActionResult GameWorld::manage_farm(Character &actor, Character &vendor, Holding &market,
                                    SocialAction action)
{
    using enum ActionResult;
    using enum SocialAction;
    auto x = actor.id().value;
    auto &bag = actor.bag();
    if (action == PurchaseLand) {
        if (market.owner)
            return Busy;
        auto result = purchase(actor, vendor, Holding::land_price, nullptr);
        if (result != ServiceResult::Done)
            return trade_result(result);
        market.owner = x;
        market.fields = 1;
        market.hours = 0;
        return Done;
    }
    else {
        if (market.owner != x)
            return Target;
        if (action == ExpandFarm) {
            if (!bag.remove(game::wood, Holding::wood_per_field))
                return Stock;
            ++market.fields;
        }
        else {
            if (!market.harvest)
                return Stock;
            if (!bag.add(game::grain, 1))
                return Capacity;
            --market.harvest;
        }
        return Done;
    }
}

ActionResult GameWorld::deliver(Character &actor, Character &vendor, Holding const &market)
{
    if (vendor.bag().quantity_of(game::grain.keyid))
        return ActionResult::Unavailable;
    auto result =
        purchase(vendor, actor, market.delivery_fee(), &game::grain, Holding::delivery_quantity);
    if (result == ServiceResult::Done) {
        campaign_->remember(vendor.id().value, actor.id().value).trust += 3;
        ++actor.renown_;
    }
    return trade_result(result);
}

ActionResult GameWorld::ransom(Character &actor, Character &other, Character &broker)
{
    using enum ActionResult;
    auto &party = *actor.party();
    if (party.leader() != actor.id() || !party.has_captive(other.id()) || other.dead())
        return Target;
    auto result = purchase(broker, actor, Campaign::ransom_fee, nullptr);
    if (result != ServiceResult::Done)
        return trade_result(result);
    std::erase(party.captives_, other.id());
    auto &host = *broker.party();
    host.edit_members().push_back(other.id());
    other.party_ = &host;
    other.recover(0);
    return Done;
}

ActionResult GameWorld::apply_nearby(Character &actor, Character &other, SocialRequest request)
{
    using enum ActionResult;
    using enum SocialAction;
    auto const x = actor.id().value, y = other.id().value;
    auto &state = *campaign_;
    auto &party = *actor.party();
    auto const action = request.action;
    auto &bag = actor.bag();
    auto &goods = other.bag();
    auto const *item = game::find_resource(request.item);
    if (action == Loot) {
        if (!other.dead() || !item)
            return Target;
        if (!bag.add(*item, 1))
            return Capacity;
        if (other.loot(*item))
            return Done;
        bag.remove(*item, 1);
        return Stock;
    }
    if (other.dead())
        return Target;
    auto injury = std::ranges::find(state.wounded, y, &Casualty::person);
    if (action == Capture) {
        auto &source = *other.party();
        if (!can_capture(actor, other))
            return Target;
        other.ai_controller()->set_order(CompanionOrder::None);
        source.remove_from_formation(other.id());
        std::erase(source.edit_members(), other.id());
        party.captives_.push_back(other.id());
        other.party_ = &party;
        state.wounded.erase(injury);
        other.set_wounded(false);
        return Done;
    }
    if (action == Tend) {
        if (!can_tend(actor, other))
            return Target;
        if (!bag.remove(game::meal, 1))
            return Stock;
        if (injury != state.wounded.end())
            state.wounded.erase(injury);
        other.recover(std::max(0.F, other.health().lost() - 40.F));
        ++state.remember(y, x).trust;
        return Done;
    }
    if (other.incapacitated() || !other.ai_controller())
        return Unavailable;
    if (action == Supply) {
        if (!can_supply(actor, other) || !item ||
            item->category != game::ResourceCategory::Equipment)
            return Target;
        if (!bag.quantity_of(request.item))
            return Stock;
        if (!goods.add(*item, 1))
            return Capacity;
        bag.remove(*item, 1);
        return Done;
    }
    return Target;
}

OutpostView GameWorld::outpost_view(Character const &actor, Outpost const &camp,
                                    bool at_market) const
{
    auto const &gang = parties_.at(camp.party);
    auto const &zone = *gang.raid_zone();
    auto const &party = *actor.party();
    auto count = defenders(*this, gang);
    OutpostView view{camp.party,
                     camp.ruler,
                     count,
                     camp.contractor ? camp.reward
                     : count         ? 5 + 2 * count
                                     : 0,
                     {zone.x, zone.z},
                     camp.contractor == actor.id().value};
    if (!actor.can_act() || party.has_captive(actor.id()))
        return view;
    view.commission = at_market && count && !camp.contractor;
    view.collect = at_market && view.accepted && !count && camp.ruler == party.keyid();
    if (camp.ruler && garrison(parties_.at(camp.ruler), zone))
        view.claim = ActionResult::Busy;
    else if (!count && party.leader() == actor.id() && camp.ruler != party.keyid())
        view.claim = zone.contains(actor.position()) ? ActionResult::Done : ActionResult::Distance;
    return view;
}

ActionResult GameWorld::apply_outpost(Character &actor, SocialRequest request, Character *broker)
{
    using enum ActionResult;
    auto &state = *campaign_;
    auto camp = std::ranges::find(state.camps, request.target, &Outpost::party);
    if (camp == state.camps.end())
        return Target;
    auto view = outpost_view(actor, *camp, broker != nullptr);
    if (request.action == SocialAction::Claim) {
        if (view.claim != Done)
            return view.claim;
        camp->ruler = actor.party()->keyid();
        camp->hours = 0;
    }
    else if (request.action == SocialAction::Commission) {
        if (!view.commission)
            return Busy;
        camp->contractor = actor.id().value;
        camp->reward = view.reward;
    }
    else {
        if (!view.collect)
            return Unavailable;
        if (!actor.bag().add(game::moneta, camp->reward))
            return Capacity;
        actor.renown_ += camp->reward;
        camp->contractor = camp->reward = 0;
        auto &report = state.remember(broker->id().value, actor.id().value);
        report.camp = camp->party;
        report.hour = local_hour_;
        report.trust += 2;
    }
    return Done;
}

CampaignView GameWorld::campaign_view(Character const &actor,
                                      std::span<CharacterSnapshot const> nearby) const
{
    auto const &state = *campaign_;
    auto const id = actor.id().value;
    auto const &party = *actor.party();
    auto const *horse = state.horse_for(id);
    bool const free = !actor.dead() && !party.has_captive(actor.id()) && !relations_.detained(id);
    bool const ready = free && actor.can_act();
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    CampaignView view;
    view.escape = free && std::ranges::any_of(state.wounded, [&](auto const &w) {
                      return w.person == id && w.captor;
                  });
    view.ride = ready && horse && mount_access(actor, *horse, collision) == ActionResult::Done &&
                (!horse->rider || beside_horse(actor, false).has_value());
    bool at_market = false;
    for (auto const &m : state.markets) {
        auto const &vendor = character({m.vendor});
        auto &market = view.markets.emplace_back();
        market.vendor = m.vendor;
        if (!m.sign.value().empty()) {
            auto const &sign = continent_.shop_signs().at(m.sign.value());
            if (glm::distance(actor.position(), sign.base) <= 18.F) {
                auto const &goods =
                    sign.goods == ShopSign::Goods::Grain ? game::grain : game::sword;
                bool const open = glm::distance(vendor.position(), sign.base) <= 4.F &&
                                  market_status(actor, vendor) == ActionResult::Done;
                market.sign = MarketView::Sign{sign.base, goods.keyid, open};
            }
        }
        market.accessible = ready && market_access(actor, vendor, collision) == ActionResult::Done;
        if (market.accessible) {
            at_market = true;
            market.buy_horse = !horse || horse->dead();
            market.buy_land = !m.owner;
            if (m.owner == id) {
                market.fields = m.fields;
                market.expand = true;
                market.harvest = m.harvest;
            }
            if (!vendor.bag().quantity_of(game::grain.keyid))
                market.delivery = m.delivery_fee();
        }
        else if (!market.sign || !market.sign->open)
            continue;

        // A readable sign publishes the same offers, without extending trade range.
        for (auto item : game::resources) {
            auto const held = actor.bag().quantity_of(item->keyid);
            auto const stock = vendor.bag().quantity_of(item->keyid);
            if (!held && !stock && (!market.sign || market.sign->featured != item->keyid))
                continue;
            if (auto price = trade_price(actor, vendor, *item))
                market.items.push_back({item->keyid, held, stock, *price});
        }
        std::ranges::sort(market.items, {}, [&](auto const &item) {
            return std::tuple{item.stock < item.price.quantity,
                              market.sign && item.id != market.sign->featured, item.id};
        });
    }
    if (at_market && party.leader() == actor.id())
        for (auto captive : party.captives())
            if (!character(captive).dead())
                view.ransoms.push_back(captive.value);
    for (auto const &camp : state.camps)
        view.camps.push_back(outpost_view(actor, camp, at_market));
    for (auto const &other : nearby) {
        if (other.keyid == id || glm::distance(actor.position(), other.pose.position()) > 4)
            continue;
        auto const &person = character({other.keyid});
        auto report = std::ranges::find_if(state.reports, [&](auto const &r) {
            return r.witness == other.keyid && r.subject == id;
        });
        if (!person.dead() && !person.wounded() && !party.has_member(person.id()) &&
            report == state.reports.end())
            continue;
        auto &entry = view.nearby.emplace_back();
        entry.id = other.keyid;
        entry.wounded = person.wounded();
        if (report != state.reports.end())
            entry.report = *report;
        if (!ready || !in_reach(actor, person, collision))
            continue;
        entry.capture = can_capture(actor, person);
        entry.tend = can_tend(actor, person);
        entry.supply = can_supply(actor, person);
        if (!other.dead && !entry.supply)
            continue;
        for (auto item : game::resources) {
            auto key = item->keyid;
            if (other.dead) {
                unsigned qty = other.bag.quantity_of(key) + unsigned(other.main_hand == key) +
                               unsigned(std::ranges::any_of(other.equipment, [&](auto const &e) {
                                   return e.second == key;
                               }));
                if (qty)
                    entry.items.push_back({key, qty});
            }
            else if (item->category == game::ResourceCategory::Equipment &&
                     actor.bag().quantity_of(key))
                entry.items.push_back({key, 1});
        }
    }
    std::stable_partition(view.nearby.begin(), view.nearby.end(),
                          [&](auto const &p) { return p.wounded || character({p.id}).dead(); });
    return view;
}

bool GameWorld::garrison(Party const &owner, RaidZone const &zone) const
{
    auto guards = [&](CharacterId id) {
        auto &a = character(id);
        return defending(a) && zone.contains(a.position());
    };
    return (owner.leader() && guards(*owner.leader())) ||
           std::ranges::any_of(owner.members(), guards);
}

void GameWorld::advance_campaign(double from, double to)
{
    auto &state = *campaign_;
    double const hours = to - from;
    auto const dawn = std::floor(to / 24) > std::floor(from / 24);
    std::erase_if(state.wounded, [&](auto &w) {
        w.hours -= hours;
        if (w.hours > 0)
            return false;
        auto &c = character({w.person});
        c.recover(c.health().maximum() * .6F);
        return true;
    });
    if (dawn && southfield_) {
        auto &farmer = character({southfield_->farmer});
        if (farmer.can_act())
            farmer.bag().add(game::grain, 1);
    }
    for (auto &m : state.markets) {
        if (dawn && m.economy.value())
            market_day(character({m.vendor}), m, static_cast<unsigned>(to / 24));
        else if (dawn && m.grain_base > 2) {
            auto &vendor = character({m.vendor});
            if (!vendor.dead() && vendor.bag().remove(game::grain, 1))
                vendor.bag().add(game::moneta, m.grain_base);
        }
        if (!m.owner)
            continue;
        m.hours += hours;
        while (m.hours >= 12) {
            m.hours -= 12;
            m.harvest += m.fields;
        }
    }
    for (auto &camp : state.camps) {
        camp.hours += hours;
        if (camp.hours < 24)
            continue;
        camp.hours -= 24;
        auto &gang = parties_.at(camp.party);
        auto zone = *gang.raid_zone();
        if (camp.ruler && defenders(*this, gang))
            camp.ruler = 0;
        if (camp.ruler) {
            auto &owner = parties_.at(camp.ruler);
            if (garrison(owner, zone)) {
                if (owner.leader())
                    character(*owner.leader()).bag().add(game::moneta, 3);
                continue;
            }
            camp.ruler = 0;
        }
        auto count = defenders(*this, gang);
        if (count >= 12 || !gang.leader())
            continue;
        auto const &leader = character(*gang.leader());
        glm::vec2 point{zone.x + float(count % 4), zone.z + float(count / 4)};
        WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
        auto ground = collision.ground_height(point);
        if (!ground || !collision.can_stand({point.x, *ground, point.y}, .3F, 1.8F))
            continue;
        auto id = character_roster_.back()->id().value + 1;
        while (retired_character_ids_.contains(id))
            ++id;
        spawn_npc(camp.party,
                  {.keyid = id,
                   .name = "Raider",
                   .gender = leader.gender(),
                   .age = 22,
                   .combat_behavior = CombatBehavior::Aggressive,
                   .main_hand = leader.loadout().main_hand(),
                   .model = leader.model_config()},
                  {.position = {point.x, *ground, point.y}});
    }
}
} // namespace lc1
