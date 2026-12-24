#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <cmath>

namespace lc1 {
namespace {
unsigned defenders(GameWorld const &world, Party const &party)
{
    auto fighting = [&](CharacterId id) {
        auto const &c = world.character(id);
        return c.can_act();
    };
    return unsigned(party.leader() && fighting(*party.leader())) +
           unsigned(std::ranges::count_if(party.members(), fighting));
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
    auto &state = *campaign_;
    auto const x = actor.id().value, y = request.target;
    auto const action = request.action;
    auto &bag = actor.bag();
    auto &party = *actor.party();
    WorldCollision collision{continent_, trees_, ore_nodes_, &terrain_};
    if (action == Escape) {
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
            auto const cost = std::min(5U, bag.quantity_of(game::moneta.keyid));
            if (cost && character({injury->captor}).bag().add(game::moneta, cost))
                bag.remove(game::moneta, cost);
            actor.transform_.position = pos;
            actor.recover(actor.health().maximum() * .7F);
            state.wounded.erase(injury);
            return Done;
        }
        return Unavailable;
    }
    if (actor.incapacitated())
        return Unavailable;
    if (action == Ride) {
        auto horse = std::ranges::find(state.horses, x, &Horse::owner);
        if (horse == state.horses.end() || horse->dead() || !actor.on_ground() ||
            actor.debug_flying())
            return Unavailable;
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
            if (glm::distance(actor.position(), horse->position()) > Horse::reach ||
                collision.segment_blocked(actor.eye_position(),
                                          horse->position() + glm::vec3{0, 1, 0}, 0))
                return Distance;
            if (!actor.posture().upright() ||
                !collision.can_stand(horse->position(), std::max(Horse::radius, actor.half_width()),
                                     actor.height() + saddle_height))
                return Unavailable;
            actor.transform_.position = horse->position();
            actor.set_body_yaw(horse->yaw);
            horse->rider = x;
            horse->ai = HorseAi{};
            actor.mounted_ = &mount_motion_.at(horse->id());
        }
        return Done;
    }
    auto nearby_market = [&] {
        return std::ranges::find_if(state.markets, [&](auto &m) {
            auto &v = character({m.vendor});
            return v.ai_controller() && v.can_act() &&
                   !relations_.wanted(x, v.party()->faction()) && !is_hostile(v, actor) &&
                   !is_hostile(actor, v) && glm::distance(v.position(), actor.position()) <= 4 &&
                   !collision.segment_blocked(actor.eye_position(), v.eye_position(), 0);
        });
    };
    if (action == Claim || action == Commission || action == Collect) {
        auto camp = std::ranges::find(state.camps, y, &Outpost::party);
        if (camp == state.camps.end())
            return Target;
        auto &gang = parties_.at(y);
        auto count = defenders(*this, gang);
        if (action == Claim) {
            if (camp->ruler && garrison(parties_.at(camp->ruler), *gang.raid_zone()))
                return Busy;
            if (count || party.leader() != actor.id() || camp->ruler == party.keyid())
                return Unavailable;
            if (!gang.raid_zone()->contains(actor.position()))
                return Distance;
            camp->ruler = party.keyid();
            camp->hours = 0;
            return Done;
        }
        auto market = nearby_market();
        if (market == state.markets.end())
            return Distance;
        if (action == Commission) {
            if (!count || camp->contractor)
                return Busy;
            camp->contractor = x;
            camp->reward = 5 + count * 2;
        }
        else {
            if (camp->contractor != x || count || camp->ruler != party.keyid())
                return Unavailable;
            if (!bag.add(game::moneta, camp->reward))
                return Capacity;
            actor.renown_ += camp->reward;
            camp->contractor = camp->reward = 0;
            auto &report = state.remember(market->vendor, x);
            report.camp = y;
            report.hour = state.hour;
            report.trust += 2;
        }
        return Done;
    }
    if (!characters_.contains(y) || x == y)
        return Target;
    auto &other = character({y});
    auto &goods = other.bag();
    if (action == Ransom) {
        if (party.leader() != actor.id() || !party.has_captive(other.id()) || other.dead())
            return Target;
        auto market = nearby_market();
        if (market == state.markets.end())
            return Distance;
        auto &broker = character({market->vendor});
        if (broker.bag().quantity_of(game::moneta.keyid) < 6)
            return Funds;
        if (purchase(broker, actor, 6, nullptr) != ServiceResult::Done)
            return Capacity;
        std::erase(party.captives_, other.id());
        auto &host = *character({market->vendor}).party();
        host.edit_members().push_back(other.id());
        other.party_ = &host;
        other.recover(0);
        return Done;
    }
    if (glm::distance(actor.position(), other.position()) > 4 ||
        collision.segment_blocked(actor.eye_position(), other.eye_position(), 0))
        return Distance;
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
        if (injury == state.wounded.end() || !source.raid_zone() ||
            !source.has_member(other.id()) || !other.ai_controller() ||
            source.contract(other.id()) || &source == &party || party.leader() != actor.id())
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
        if (other.party() != &party || !party.has_member(other.id()) || !other.health().lost())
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
        if (!party.can_manage_equipment(actor.id(), other.id(), false) || other.party() != &party ||
            !item || item->category != game::ResourceCategory::Equipment)
            return Target;
        if (!bag.quantity_of(request.item))
            return Stock;
        if (!goods.add(*item, 1))
            return Capacity;
        bag.remove(*item, 1);
        return Done;
    }
    if (is_hostile(actor, other) || is_hostile(other, actor))
        return Hostile;
    auto market = std::ranges::find(state.markets, y, &Holding::vendor);
    if (market == state.markets.end() || relations_.wanted(x, other.party()->faction()) ||
        relations_.relation(party.faction(), other.party()->faction()).opinion <= -50)
        return Embargo;

    if (action == BuyHorse) {
        auto previous = std::ranges::find(state.horses, x, &Horse::owner);
        if (previous != state.horses.end() && !previous->dead())
            return Unavailable;
        if (bag.quantity_of(game::moneta.keyid) < 8)
            return Funds;
        auto pos = beside_horse(actor, true);
        if (!pos)
            return Unavailable;
        if (purchase(actor, other, 8, nullptr) != ServiceResult::Done)
            return Capacity;
        unsigned id = 1;
        for (auto &horse : state.horses)
            id = std::max(id, horse.keyid + 1);
        if (previous != state.horses.end())
            previous->owner = 0;
        state.horses.push_back({id, x, 0, pos->x, pos->y, pos->z, actor.body_yaw()});
        add_mount_motion(state.horses.back());
        return Done;
    }
    if (action == PurchaseLand) {
        if (market->owner)
            return Busy;
        if (bag.quantity_of(game::moneta.keyid) < 15)
            return Funds;
        if (purchase(actor, other, 15, nullptr) != ServiceResult::Done)
            return Capacity;
        market->owner = x;
        market->fields = 1;
        market->hours = 0;
        return Done;
    }
    if (action == ExpandFarm || action == Harvest) {
        if (market->owner != x)
            return Target;
        if (action == ExpandFarm) {
            if (!bag.remove(game::wood, 2))
                return Stock;
            ++market->fields;
        }
        else {
            if (!market->harvest)
                return Stock;
            if (!bag.add(game::grain, 1))
                return Capacity;
            --market->harvest;
        }
        return Done;
    }
    if (southfield_ && y == southfield_->merchant && !southfield_->market_open())
        return Unavailable;
    ServiceResult result;
    if (action == Deliver) {
        if (goods.quantity_of(game::grain.keyid))
            return Unavailable;
        result = purchase(other, actor, market->delivery_fee(), &game::grain, 3);
    }
    else {
        if ((action != Buy && action != Sell) || !item ||
            (item != &game::grain && item->category != game::ResourceCategory::Equipment))
            return Target;
        auto const grain = item == &game::grain;
        auto const price =
            grain ? market->price(goods.quantity_of(request.item)) : state.equipment_price(y, x);
        auto const cost = action == Buy ? price : (grain ? price - 1 : 5U);
        result =
            action == Buy ? purchase(actor, other, cost, item) : purchase(other, actor, cost, item);
    }
    if (result == ServiceResult::Stock)
        return Stock;
    if (result == ServiceResult::Funds)
        return Funds;
    if (result != ServiceResult::Done)
        return Capacity;
    state.remember(y, x).trust += action == Deliver ? 3 : 1;
    if (action == Deliver)
        ++actor.renown_;
    return Done;
}

bool GameWorld::garrison(Party const &owner, RaidZone const &zone) const
{
    auto guards = [&](CharacterId id) {
        auto &a = character(id);
        return a.can_act() && zone.contains(a.position());
    };
    return (owner.leader() && guards(*owner.leader())) ||
           std::ranges::any_of(owner.members(), guards);
}

void GameWorld::advance_campaign(double hours)
{
    auto &state = *campaign_;
    auto const dawn = std::floor((state.hour + hours) / 24) > std::floor(state.hour / 24);
    state.hour += hours;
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
        if (dawn && m.grain_base > 2) {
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
