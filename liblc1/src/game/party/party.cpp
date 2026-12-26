#include "lc1/game/party/party.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"

#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace lc1 {

Party::Party(std::uint32_t keyid, std::uint32_t faction) : keyid_(keyid), faction_(faction)
{
}

void Party::restore_roster(Character *leader, std::vector<Character *> members,
                           std::vector<Character *> captives)
{
    if (roster_restored_)
        throw Error("party {} roster is already restored", keyid_);
    std::vector<CharacterId> member_ids;
    std::vector<CharacterId> captive_ids;
    member_ids.reserve(members.size());
    captive_ids.reserve(captives.size());
    for (auto const *member : members)
        member_ids.push_back(member->id());
    for (auto const *captive : captives)
        captive_ids.push_back(captive->id());
    leader_ = leader ? std::optional{leader->id()} : std::nullopt;
    edit_members() = std::move(member_ids);
    captives_ = std::move(captive_ids);
    roster_restored_ = true;
}

Formation const *Party::order_for(std::uint32_t member) const
{
    for (auto const *orders : {&selection_orders_, &formations_})
        for (auto const &order : *orders)
            if (std::ranges::contains(order.members, member))
                return &order;
    return nullptr;
}

Formation Party::selection(std::span<std::uint32_t const> members) const
{
    Formation view{.number = 0};
    if (!members.empty()) {
        auto const *source = order_for(members.front());
        if (source &&
            std::ranges::all_of(members, [&](auto id) { return order_for(id) == source; })) {
            view = *source;
            view.number = 0;
            if (view.members.size() == members.size())
                return view;
            if (!std::ranges::contains(members, view.commander))
                view.commander = 0;
        }
    }
    view.members.assign(members.begin(), members.end());
    return view;
}

void Party::clear_selection_orders(std::span<std::uint32_t const> members)
{
    for (auto &order : selection_orders_) {
        std::erase_if(order.members, [&](auto id) { return std::ranges::contains(members, id); });
        if (std::ranges::contains(members, order.commander))
            order.commander = 0;
    }
    std::erase_if(selection_orders_, [](auto const &order) { return order.members.empty(); });
}

void Party::remove_from_formation(CharacterId member)
{
    clear_selection_orders({&member.value, 1});
    for (auto &group : formations_) {
        std::erase(group.members, member.value);
        if (group.commander == member.value)
            group.commander = 0;
    }
    std::erase_if(formations_, [](auto const &group) { return group.members.empty(); });
}

void Party::change_leader(CharacterLookup const &characters, std::optional<CharacterId> leader)
{
    if (!roster_restored_)
        throw Error("party {} roster is not restored", keyid_);
    if (leader == leader_)
        return;
    if (leader && (characters(*leader).party() != this || !has_member(*leader)))
        throw Error("party {} new leader must be an ordinary member", keyid_);
    // Allocate before changing either role, preserving the roster on failure.
    if (leader_)
        edit_members().push_back(*leader_);
    if (leader) {
        std::erase(edit_members(), *leader);
        remove_from_formation(*leader);
        std::erase_if(contracts_, [&](auto const &c) { return c.member == leader->value; });
        // A leader cannot keep a companion order targeting itself.
        auto &character = characters(*leader);
        if (character.companion_order() != CompanionOrder::None)
            character.ai_controller()->set_order(CompanionOrder::None);
    }
    auto const previous = leader_;
    leader_ = leader;
    if (!leader_) {
        formations_.clear();
        selection_orders_.clear();
        for (auto id : members()) {
            auto &member = characters(id);
            if (member.companion_order() != CompanionOrder::None)
                member.ai_controller()->set_order(CompanionOrder::None);
        }
    }
    spdlog::info("[party] id={} leader changed from={} to={}", keyid_,
                 previous ? previous->value : 0, leader_ ? leader_->value : 0);
}

bool Party::has_member(CharacterId character) const
{
    return std::ranges::contains(members(), character);
}

bool Party::has_captive(CharacterId character) const
{
    return std::ranges::contains(captives_, character);
}

bool Party::can_manage_equipment(CharacterId actor, CharacterId target, bool target_is_player) const
{
    return actor == target || (leader_ == actor && !target_is_player && has_member(target));
}

bool Party::can_command(Character const &commander, Character const &member) const
{
    return leader_ == commander.id() && commander.party() == this && member.party() == this &&
           &commander != &member && has_member(member.id()) && !has_captive(member.id()) &&
           member.ai_controller();
}

void Party::command(Character const &commander, Character &member, CompanionOrder order)
{
    if (!can_command(commander, member) ||
        (order != CompanionOrder::Follow && order != CompanionOrder::Wait))
        throw Error("character {} cannot command character {} in party {}", commander.id().value,
                    member.id().value, keyid_);
    remove_from_formation(member.id());
    auto const previous = member.companion_order();
    member.ai_controller()->set_order(order);
    if (previous != order)
        spdlog::info("[ai] party={} commander={} character={} order={}", keyid_,
                     commander.id().value, member.id().value,
                     order == CompanionOrder::Follow ? "follow" : "wait");
}

ServiceContract const *Party::contract(CharacterId id) const
{
    auto it = std::ranges::find(contracts_, id.value, &ServiceContract::member);
    return it == contracts_.end() ? nullptr : &*it;
}

bool Party::can_afford(Character const &leader, Character const &candidate) const
{
    auto const &terms = candidate.recruitment();
    return has_captive(candidate.id()) || terms.type == ServiceType::Companion ||
           (leader.renown() >= terms.minimum_renown &&
            leader.bag().quantity_of(game::moneta.keyid) >= terms.signing_bonus);
}

void Party::dismiss(Character &leader, Character &member)
{
    if (!can_command(leader, member) || !contract(member.id()))
        throw Error("not a contracted member");
    dismissals_.push_back(member.id());
}

void Party::update_service(double hours, CharacterLookup const &characters,
                           std::map<std::uint32_t, Party> &parties)
{
    auto *commander = leader_ ? &characters(*leader_) : nullptr;
    std::erase_if(contracts_, [&](ServiceContract &c) {
        auto id = CharacterId{c.member};
        auto &member = characters(id);
        if (member.dead())
            return true;
        if (!std::ranges::contains(dismissals_, id)) {
            auto settle = [&] {
                if (!c.missed_weeks || !commander ||
                    c.arrears() > commander->bag().quantity_of(game::moneta.keyid))
                    return;
                if (commander->bag().remove(game::moneta, static_cast<std::uint32_t>(c.arrears())))
                    c.missed_weeks = 0;
            };
            settle();
            c.hours_remaining -= hours;
            while (c.hours_remaining <= 0 && c.missed_weeks < 3) {
                c.hours_remaining += 168;
                ++c.missed_weeks;
                settle();
            }
            if (c.missed_weeks < 3)
                return false;
        }
        auto &home = parties.at(c.home_party);
        home.edit_members().push_back(id);
        std::erase(edit_members(), id);
        remove_from_formation(id);
        member.party_ = &home;
        if (auto *ai = member.ai_controller())
            ai->resume_behavior();
        spdlog::info("[party] character={} left party={} unpaid={}", id.value, keyid_, c.arrears());
        return true;
    });
    dismissals_.clear();
}

bool Party::can_recruit(Character const &recruiter, Character const &candidate) const
{
    auto const *source = candidate.party();
    if (!roster_restored_ || !source || !source->roster_restored_ || &recruiter == &candidate ||
        recruiter.party() != this || leader_ != recruiter.id() ||
        source->leader_ == candidate.id() || has_member(candidate.id()))
        return false;
    if (source == this)
        return has_captive(candidate.id());
    // Older saves also write Companion for residents without an offer.
    auto const type = candidate.recruitment().type;
    if (type != ServiceType::Volunteer && type != ServiceType::Mercenary &&
        !dynamic_cast<PlayerCharacterController const *>(candidate.controller()))
        return false;
    return !source->contract(candidate.id()) && source->has_member(candidate.id()) &&
           !source->has_captive(candidate.id()) && !has_captive(candidate.id());
}

void Party::recruit(Character &recruiter, Character &candidate)
{
    if (!can_recruit(recruiter, candidate) || !can_afford(recruiter, candidate))
        throw Error("character {} cannot recruit character {} into party {}", recruiter.id().value,
                    candidate.id().value, keyid_);
    auto *source = candidate.party_;
    auto *ai = candidate.ai_controller();
    // Allocate before mutating the source so allocation failure preserves membership.
    auto const &terms = candidate.recruitment();
    if (source != this && terms.type != ServiceType::Companion) {
        edit_members().reserve(members().size() + 1);
        contracts_.push_back({candidate.id().value, source->keyid_, terms.type, terms.weekly_wage});
        if (!recruiter.bag().remove(game::moneta, terms.signing_bonus)) {
            contracts_.pop_back();
            throw Error("unpaid signing bonus");
        }
    }
    edit_members().push_back(candidate.id());
    if (source != this) {
        source->remove_from_formation(candidate.id());
        std::erase(source->edit_members(), candidate.id());
    }
    std::erase(source->captives_, candidate.id());
    candidate.party_ = this;
    // AI recruits follow the new leader; human recruits keep their input controller.
    if (ai)
        ai->set_order(CompanionOrder::Follow);
    spdlog::info("[party] recruited character={} by={} from_party={} to_party={} control={}",
                 candidate.id().value, recruiter.id().value, source->keyid(), keyid_,
                 ai ? "ai-follow" : "player");
}

} // namespace lc1

namespace lc1 {

std::uint32_t Party::keyid() const
{
    return keyid_;
}

std::uint32_t Party::faction() const
{
    return faction_;
}

std::optional<CharacterId> Party::leader() const
{
    return leader_;
}

std::vector<CharacterId> const &Party::members() const
{
    return *members_;
}

std::vector<CharacterId> &Party::edit_members()
{
    if (members_.use_count() != 1)
        members_ = std::make_shared<std::vector<CharacterId>>(*members_);
    return *members_;
}

std::vector<CharacterId> const &Party::captives() const
{
    return captives_;
}

} // namespace lc1
