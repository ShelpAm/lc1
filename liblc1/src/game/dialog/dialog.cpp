#include "lc1/game/dialog/dialog.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/crafting.hpp"

#include <rfl/enums.hpp>
#include <rfl/yaml.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <ranges>
#include <unordered_set>
#include <utility>

namespace lc1 {
namespace {

std::optional<game::Recipe> salvage_recipe(game::ResourceDefinition const &item,
                                           std::uint32_t quantity)
{
    auto const reward = static_cast<std::uint64_t>(item.salvage_moneta) * quantity;
    if (reward > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;
    return game::Recipe{{{&item, quantity}}, {{&game::moneta, static_cast<std::uint32_t>(reward)}}};
}

void validate_time(float seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0F)
        throw Error("invalid dialog update time");
}

bool valid_role(DialogRole role)
{
    return role == DialogRole::Talker || role == DialogRole::Target;
}

bool valid_condition(DialogCondition condition)
{
    constexpr auto conditions = rfl::get_enumerator_array<DialogCondition>();
    return std::ranges::contains(conditions | std::views::values, condition);
}

bool can_recruit(Character const &recruiter, Character const &candidate)
{
    auto const *party = recruiter.party();
    return party && party->can_recruit(recruiter, candidate);
}

bool matches(DialogCondition condition, Character const &talker, Character const &target)
{
    switch (condition) {
    case DialogCondition::Always:
        return true;
    case DialogCondition::CanRecruit:
        return can_recruit(talker, target);
    case DialogCondition::CanBeRecruited:
        return can_recruit(target, talker) && target.party()->can_afford(target, talker);
    case DialogCondition::WantsPay: {
        auto *party = target.party();
        auto *contract = party ? party->contract(talker.id()) : nullptr;
        return contract && contract->missed_weeks >= 2 && party->can_command(target, talker);
    }
    case DialogCondition::CanCommand:
        return talker.party() && talker.party()->can_command(talker, target);
    case DialogCondition::SameParty:
        return talker.party() && talker.party() == target.party();
    case DialogCondition::TalkerHurt:
        return talker.health().lost() > 0;
    case DialogCondition::TargetHurt:
        return target.health().lost() > 0;
    case DialogCondition::TargetWaiting:
        return target.companion_order() == CompanionOrder::Wait;
    case DialogCondition::TargetHasShield:
        return target.loadout().slots().contains(EquipmentType::Shield);
    case DialogCondition::TargetHasSpear:
        return target.loadout().main_hand_id() == game::spear.keyid;
    case DialogCondition::TargetHasBow:
        return target.loadout().ranged();
    case DialogCondition::TargetOutOfArrows:
        return (target.loadout().ranged() || target.loadout().stowed_bow(target.bag())) &&
               !target.ammunition();
    case DialogCondition::TargetCaptive:
        return talker.party() && talker.party()->has_captive(target.id());
    case DialogCondition::TargetOwedPay: {
        auto const *party = talker.party();
        auto const *contract = party ? party->contract(target.id()) : nullptr;
        return contract && contract->arrears() && party->can_command(talker, target);
    }
    }
    return false;
}

// Substitutions are literal; names are never evaluated as code or format strings.
template <typename T> T read_yaml(std::filesystem::path const &path)
{
    auto stream = std::ifstream{path};
    if (!stream)
        throw Error("cannot open dialog file {}", path.string());
    auto result = rfl::yaml::read<T, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!result)
        throw Error("cannot read dialog file {}: {}", path.string(), result.error().what());
    return std::move(*result);
}

struct ScriptFile {
    std::string id;
    std::string file;
};

struct CatalogFile {
    int version;
    DialogSettings settings;
    std::vector<ScriptFile> scripts;
    std::vector<DialogRule> rules;
};

} // namespace

DialogScript DialogScript::load(std::filesystem::path const &path)
{
    auto script = read_yaml<DialogScript>(path);
    try {
        script.validate();
    }
    catch (Error const &error) {
        throw Error(std::format("invalid dialog script {}: {}", path.string(), error.what()),
                    error.location());
    }
    return script;
}

void DialogScript::validate() const
{
    if (version != 3)
        throw Error("unsupported dialog script version {}", version);
    std::unordered_set<std::string> ids;
    for (auto const &node : nodes) {
        if (node.id.empty() || node.id == "end" || !ids.insert(node.id).second)
            throw Error("invalid or duplicate dialog node id '{}'", node.id);
    }
    if (!ids.contains(entry))
        throw Error("unknown dialog entry '{}'", entry);
    for (auto const &node : nodes) {
        if (!valid_role(node.speaker) || !valid_role(node.respondent))
            throw Error("unknown participant role in node '{}'", node.id);
        if (node.choices.empty() || node.choices.size() > 4)
            throw Error("dialog node '{}' must have 1 to 4 choices", node.id);
        if (auto const resource_id = node.salvage_item.value(); resource_id != 0) {
            auto const *item = game::find_resource(resource_id);
            if (!item || item->category != game::ResourceCategory::Equipment ||
                item->salvage_moneta == 0)
                throw Error("dialog node '{}' references a non-salvageable item {}", node.id,
                            resource_id);
        }
        std::unordered_set<std::string> choices;
        bool has_fallback = false;
        for (auto const &choice : node.choices) {
            if (choice.id.empty() || !choices.insert(choice.id).second)
                throw Error("invalid or duplicate choice id '{}' in node '{}'", choice.id, node.id);
            if (choice.next != "end" && !ids.contains(choice.next))
                throw Error("unknown target '{}' in node '{}' choice '{}'", choice.next, node.id,
                            choice.id);
            if (!valid_condition(choice.condition))
                throw Error("unknown dialog condition in node '{}'", node.id);
            auto const salvage_action = choice.action == DialogAction::SalvageMore ||
                                        choice.action == DialogAction::SalvageLess ||
                                        choice.action == DialogAction::SalvageReview ||
                                        choice.action == DialogAction::Salvage;
            if (choice.action != DialogAction::None && choice.action != DialogAction::Recruit &&
                choice.action != DialogAction::Follow && choice.action != DialogAction::Wait &&
                choice.action != DialogAction::Dismiss && choice.action != DialogAction::Craft &&
                choice.action != DialogAction::BuyGrain &&
                choice.action != DialogAction::SellGrain &&
                choice.action != DialogAction::BuyWood && choice.action != DialogAction::SellWood &&
                choice.action != DialogAction::BuyMeal && choice.action != DialogAction::RentBed &&
                choice.action != DialogAction::CheckOut &&
                choice.action != DialogAction::TreatTraveller &&
                choice.action != DialogAction::CollectBounty && !salvage_action)
                throw Error("unknown dialog action in node '{}'", node.id);
            if (salvage_action && node.salvage_item.value() == 0)
                throw Error("salvage action in dialog node '{}' requires salvage_item", node.id);
            if (choice.action == DialogAction::Craft) {
                if (!game::find_recipe(choice.recipe.value()))
                    throw Error("unknown crafting recipe '{}' in node '{}' choice '{}'",
                                choice.recipe.value(), node.id, choice.id);
                if (!valid_role(choice.customer.value()))
                    throw Error("unknown customer role in node '{}'", node.id);
            }
            if (!valid_role(choice.recruiter))
                throw Error("unknown recruiter role in node '{}'", node.id);
            if (choice.condition == DialogCondition::Always && choice.action == DialogAction::None)
                has_fallback = true;
        }
        if (!has_fallback)
            throw Error("dialog node '{}' needs an unconditional choice without an action",
                        node.id);
    }
}

DialogCatalog::DialogCatalog(std::filesystem::path const &path)
{
    try {
        auto file = read_yaml<CatalogFile>(path);
        if (file.version != 1)
            throw Error("unsupported dialog catalog version {}", file.version);
        settings_ = file.settings;
        for (auto seconds : {settings_.line_seconds, settings_.cooldown_seconds,
                             settings_.initial_delay, settings_.max_duration})
            validate_time(seconds);
        if (!std::isfinite(settings_.start_distance) || settings_.start_distance <= 0.0F ||
            !std::isfinite(settings_.end_distance) ||
            settings_.end_distance < settings_.start_distance || settings_.line_seconds <= 0.0F ||
            settings_.cooldown_seconds <= 0.0F || settings_.max_duration <= settings_.line_seconds)
            throw Error("invalid dialog distances or timing settings");
        for (auto const &source : file.scripts) {
            auto const relative = std::filesystem::path{source.file}.lexically_normal();
            if (source.id.empty() || scripts_.contains(source.id))
                throw Error("empty or duplicate dialog id '{}'", source.id);
            if (source.file.empty() || relative.is_absolute() || relative.has_root_path() ||
                relative == "." || std::ranges::find(relative, "..") != relative.end())
                throw Error("dialog '{}' needs a relative file within the catalog directory",
                            source.id);
            scripts_.emplace(source.id, DialogScript::load(path.parent_path() / relative));
        }
        if (scripts_.empty())
            throw Error("dialog catalog must contain scripts");
        for (auto const &rule : file.rules) {
            auto const &nodes = script(rule.dialog).nodes;
            for (auto const &opening : rule.openings.value())
                if (std::ranges::find(nodes, opening, &DialogNode::id) == nodes.end())
                    throw Error("unknown opening '{}' in dialog '{}'", opening, rule.dialog);
            validate_time(rule.idle_chat_interval.value());
            if (rule.idle_chat_interval.value() > 0 && rule.trigger != DialogTrigger::Nearby)
                throw Error("idle chat requires a Nearby rule");
            if (rule.trigger != DialogTrigger::Interaction && rule.trigger != DialogTrigger::Nearby)
                throw Error("unknown dialog trigger");
            if (rule.conditions.empty())
                throw Error("dialog rule '{}' needs conditions; use Always for a fallback",
                            rule.dialog);
            for (auto condition : rule.conditions)
                if (!valid_condition(condition))
                    throw Error("unknown condition in dialog rule '{}'", rule.dialog);
        }
        rules_ = std::move(file.rules);
    }
    catch (Error const &error) {
        throw Error(std::format("invalid dialog catalog {}: {}", path.string(), error.what()),
                    error.location());
    }
}

DialogScript const &DialogCatalog::script(std::string_view id) const
{
    auto const found = scripts_.find(id);
    if (found == scripts_.end())
        throw Error("unknown dialog id '{}'", id);
    return found->second;
}

DialogRule const *DialogCatalog::match(Character const &talker, Character const &target,
                                       DialogTrigger trigger) const
{
    for (auto const &rule : rules_) {
        if (rule.trigger == trigger && (rule.talker == 0 || rule.talker == talker.id().value) &&
            (rule.target == 0 || rule.target == target.id().value) &&
            target.renown() >= rule.minimum_target_renown.value() &&
            std::ranges::all_of(rule.conditions,
                                [&](auto condition) { return matches(condition, talker, target); }))
            return &rule;
    }
    return nullptr;
}

std::string_view DialogCatalog::select(Character const &talker, Character const &target,
                                       DialogTrigger trigger) const
{
    if (auto const *rule = match(talker, target, trigger)) {
        return rule->dialog;
    }
    return {};
}

Dialog::Dialog(DialogScript const &script) : script_(&script)
{
}

bool Dialog::start(Character &talker, Character &target)
{
    return start(talker, target, script_->entry);
}

bool Dialog::start(Character &talker, Character &target, std::string_view opening)
{
    if (state_.target || &target == &talker)
        return false;
    state_.target = &target;
    state_.talker = &talker;
    enter(opening);
    state_.opening_index = state_.node_index;
    return true;
}

Character *Dialog::participant(DialogRole role) const
{
    return role == DialogRole::Talker ? state_.talker : state_.target;
}

Character *Dialog::speaker() const
{
    if (!state_.target)
        return nullptr;
    auto const &node = script_->nodes[state_.node_index];
    return participant(state_.pending_choice ? node.respondent : node.speaker);
}

Character *Dialog::respondent() const
{
    return state_.target && !state_.pending_choice
               ? participant(script_->nodes[state_.node_index].respondent)
               : nullptr;
}

bool Dialog::contains(Character const &character) const
{
    return state_.talker == &character || state_.target == &character;
}

bool Dialog::available(DialogChoice const &choice) const
{
    if (!matches(choice.condition, *state_.talker, *state_.target))
        return false;
    if (choice.action == DialogAction::SalvageMore)
        return state_.salvage_quantity < state_.salvage_held;
    if (choice.action == DialogAction::SalvageLess)
        return state_.salvage_quantity > 1;
    if (choice.action == DialogAction::SalvageReview)
        return state_.salvage_held > 0;
    if (choice.action == DialogAction::Salvage) {
        auto const &item =
            *game::find_resource(script_->nodes[state_.node_index].salvage_item.value());
        auto const recipe = salvage_recipe(item, state_.salvage_quantity);
        return recipe && game::can_craft(state_.talker->bag(), *recipe);
    }
    if (choice.action == DialogAction::Craft) {
        auto const *customer = participant(choice.customer.value());
        return game::can_craft(customer->bag(), *game::find_recipe(choice.recipe.value()));
    }
    if (choice.action == DialogAction::Recruit) {
        auto const *recruiter = participant(choice.recruiter);
        auto const *candidate = participant(
            choice.recruiter == DialogRole::Talker ? DialogRole::Target : DialogRole::Talker);
        return can_recruit(*recruiter, *candidate) &&
               recruiter->party()->can_afford(*recruiter, *candidate);
    }
    if (choice.action == DialogAction::Dismiss) {
        auto *party = state_.talker->party();
        return party && party->can_command(*state_.talker, *state_.target) &&
               party->contract(state_.target->id());
    }
    if (choice.action == DialogAction::Follow || choice.action == DialogAction::Wait) {
        auto const *commander = participant(choice.recruiter);
        auto const *member = participant(
            choice.recruiter == DialogRole::Talker ? DialogRole::Target : DialogRole::Talker);
        return commander->party() && commander->party()->can_command(*commander, *member);
    }
    return true;
}

void Dialog::offer_delivery(DialogDelivery offer)
{
    state_.delivery = offer;
    state_.visible_choices.clear();
    state_.details.clear();
}

DialogDelivery const *Dialog::current_delivery() const
{
    return state_.delivery && state_.quoted && !displaying_response() ? &*state_.delivery : nullptr;
}

void Dialog::offer_bounties(std::vector<DialogBounty> offers)
{
    state_.bounties = std::move(offers);
}

std::span<std::string_view const> Dialog::market_choices() const
{
    static constexpr std::string_view shortage[]{"delivery_ask", "delivery_back"};
    static constexpr std::string_view delivery[]{"delivery_bye", "delivery_back"};
    static constexpr std::string_view withdrawn[]{"delivery_back"};
    static constexpr std::string_view ask[]{"bounty_ask"};
    static constexpr std::string_view single[]{"bounty_accept", "bounty_back"};
    static constexpr std::string_view collect[]{"bounty_collect", "bounty_back"};
    static constexpr std::string_view payments[]{"bounty_collect", "bounty_next", "bounty_previous",
                                                 "bounty_back"};
    static constexpr std::string_view browse[]{"bounty_accept", "bounty_next", "bounty_previous",
                                               "bounty_back"};
    static constexpr std::string_view receipt[]{"bounty_back"};
    if (!state_.talker || respondent() != state_.talker)
        return {};
    if (state_.delivery && !state_.delivery->fee)
        return withdrawn;
    if (state_.delivery)
        return state_.quoted ? std::span{delivery} : std::span{shortage};
    if (state_.bounties.empty() ||
        (state_.node_index != state_.opening_index && current_node_id() != script_->entry))
        return {};
    if (!state_.bounty_index)
        return ask;
    auto const &bounty = state_.bounties[*state_.bounty_index];
    if (!bounty.pending())
        return receipt;
    if (bounty.status == DialogBounty::Status::Payable) {
        if (state_.bounties.size() == 1)
            return collect;
        return payments;
    }
    if (state_.bounties.size() == 1)
        return single;
    return browse;
}

std::size_t Dialog::response_count() const
{
    return state_.visible_choices.size() + market_choices().size();
}

DialogBounty const *Dialog::current_bounty() const
{
    return state_.bounty_index && !displaying_response() ? &state_.bounties[*state_.bounty_index]
                                                         : nullptr;
}

DialogBounty const *Dialog::bounty_request(Character const &actor, int response_index) const
{
    if (respondent() != &actor || !state_.bounty_index || response_index < 0)
        return nullptr;
    auto const choice = response_id(response_index);
    if (choice != "bounty_accept" && choice != "bounty_collect")
        return nullptr;
    return current_bounty();
}

void Dialog::resolve_bounty(bool success)
{
    using enum DialogBounty::Status;
    auto &status = state_.bounties[*state_.bounty_index].status;
    begin_response(status == Payable ? "bounty_collect" : "bounty_accept");
    status = !success ? Unavailable : status == Payable ? Paid : Accepted;
}

void Dialog::respond(Character &character, int response_index)
{
    if (respondent() != &character || response_index < 0 ||
        static_cast<std::size_t>(response_index) >= response_count())
        return;
    if (static_cast<std::size_t>(response_index) >= state_.visible_choices.size()) {
        auto const id = response_id(response_index);
        if (id == "bounty_next" || id == "bounty_previous") {
            auto &index = *state_.bounty_index;
            auto const count = state_.bounties.size();
            index = (index + (id == "bounty_next" ? 1 : count - 1)) % count;
            state_.instant = true;
        }
        else if (id == "bounty_back" || id == "delivery_back") {
            if (auto const *offer = current_bounty(); offer && !offer->pending())
                state_.bounties.erase(state_.bounties.begin() + *state_.bounty_index);
            state_.bounty_index.reset();
            state_.delivery.reset();
            begin_response(id, current_node_id());
        }
        else if (id == "bounty_ask") {
            state_.bounty_index = 0;
            begin_response(id);
        }
        else if (id == "delivery_ask") {
            state_.quoted = true;
            begin_response(id);
        }
        else if (id == "delivery_bye")
            begin_response(id, "end");
        return;
    }
    auto const choice_index = state_.visible_choices[response_index];
    auto const &choice = script_->nodes[state_.node_index].choices[choice_index];
    auto const item_id = script_->nodes[state_.node_index].salvage_item.value();
    if (item_id != 0 && choice.action != DialogAction::None &&
        state_.talker->bag().quantity_of(item_id) != state_.salvage_held) {
        refresh(true);
        return;
    }
    // Resolve the previously displayed choice before checking its current eligibility.
    if (!available(choice)) {
        refresh();
        return;
    }
    if (choice.action == DialogAction::SalvageMore || choice.action == DialogAction::SalvageLess) {
        if (choice.action == DialogAction::SalvageMore)
            ++state_.salvage_quantity;
        else
            --state_.salvage_quantity;
        refresh();
        state_.instant = true;
        return;
    }
    if (choice.action == DialogAction::Salvage) {
        auto const &item = *game::find_resource(item_id);
        auto const recipe = salvage_recipe(item, state_.salvage_quantity);
        if (!recipe || !game::craft(state_.talker->bag(), *recipe)) {
            refresh();
            return;
        }
        state_.salvage_reward = recipe->outputs.front().quantity;
        state_.salvage_quantity = 1;
    }
    if (choice.action == DialogAction::Recruit) {
        auto *recruiter = participant(choice.recruiter);
        auto *candidate = participant(choice.recruiter == DialogRole::Talker ? DialogRole::Target
                                                                             : DialogRole::Talker);
        recruiter->party()->recruit(*recruiter, *candidate);
    }
    if (choice.action == DialogAction::Follow || choice.action == DialogAction::Wait) {
        auto *commander = participant(choice.recruiter);
        auto *member = participant(choice.recruiter == DialogRole::Talker ? DialogRole::Target
                                                                          : DialogRole::Talker);
        commander->party()->command(*commander, *member,
                                    choice.action == DialogAction::Follow ? CompanionOrder::Follow
                                                                          : CompanionOrder::Wait);
    }
    if (choice.action == DialogAction::Craft) {
        auto *customer = participant(choice.customer.value());
        if (!game::craft(customer->bag(), *game::find_recipe(choice.recipe.value()))) {
            refresh();
            return;
        }
    }
    if (choice.action == DialogAction::Dismiss)
        state_.talker->party()->dismiss(*state_.talker, *state_.target);
    // A repeat purchase stays on the same menu. The service HUD already confirms the trade.
    if (choice.next == current_node_id() &&
        (choice.action == DialogAction::BuyGrain || choice.action == DialogAction::SellGrain ||
         choice.action == DialogAction::BuyWood || choice.action == DialogAction::SellWood ||
         choice.action == DialogAction::BuyMeal)) {
        refresh();
        state_.instant = true;
        return;
    }
    begin_response(choice.id, choice.next);
}

void Dialog::begin_response(std::string_view id, std::string_view next)
{
    state_.pending_choice = Reply{id, next};
    state_.instant = false;
    state_.details.clear();
    state_.visible_choices.clear();
    state_.elapsed = 0.0F;
}

void Dialog::finish_response()
{
    auto const next = state_.pending_choice->next;
    state_.pending_choice.reset();
    state_.elapsed = 0;
    if (next == "end")
        clear();
    else if (!next.empty())
        enter(next);
}

void Dialog::advance(Character const &character)
{
    if (displaying_response() && speaker() == &character)
        finish_response();
}

void Dialog::update(float delta_seconds, bool automatic_response, float line_seconds)
{
    if (!state_.target)
        return;
    state_.elapsed += delta_seconds;
    if (state_.elapsed < line_seconds)
        return;
    // At most one transition per update, even after a long frame.
    if (state_.pending_choice) {
        finish_response();
        return;
    }
    if (!automatic_response)
        return;
    refresh();
    std::size_t best = 0;
    auto const &choices = script_->nodes[state_.node_index].choices;
    for (std::size_t i = 0; i < state_.visible_choices.size(); ++i)
        if (response_available(i) &&
            (!response_available(best) || choices[state_.visible_choices[i]].npc_priority >
                                              choices[state_.visible_choices[best]].npc_priority))
            best = i;
    respond(*respondent(), static_cast<int>(best));
}

void Dialog::enter(std::string_view node_id)
{
    auto const node = std::ranges::find(script_->nodes, node_id, &DialogNode::id);
    if (node->salvage_item.value() != script_->nodes[state_.node_index].salvage_item.value())
        state_.salvage_quantity = 1;
    state_.node_index = static_cast<std::size_t>(node - script_->nodes.begin());
    refresh();
}

void Dialog::refresh(bool quantity_changed)
{
    state_.instant = false;
    auto const &node = script_->nodes[state_.node_index];
    auto &details = state_.details;
    details.clear();
    for (auto const &choice : node.choices) {
        if (choice.action == DialogAction::Dismiss && available(choice)) {
            auto &c = *state_.talker->party()->contract(state_.target->id());
            details.emplace_back(DialogWages{c.weekly_wage, c.arrears()});
        }
        if (choice.action != DialogAction::Recruit)
            continue;
        auto &leader = *participant(choice.recruiter);
        auto &candidate = &leader == state_.talker ? *state_.target : *state_.talker;
        auto const &terms = candidate.recruitment();
        if (terms.type == ServiceType::Companion || !can_recruit(leader, candidate) ||
            leader.party()->has_captive(candidate.id()))
            continue;
        DialogRecruitment offer{terms, candidate.level().value(), leader.renown(),
                                leader.party()->can_afford(leader, candidate)};
        if (auto const *weapon = candidate.loadout().main_hand()) {
            auto const &definition = weapon->definition();
            if (game::find_resource(definition.keyid()))
                offer.weapon =
                    DialogRecruitment::Weapon{definition.keyid(), definition.property().attack};
        }
        details.emplace_back(offer);
    }
    if (auto const item_id = node.salvage_item.value(); item_id != 0) {
        auto const &item = *game::find_resource(item_id);
        auto const &bag = state_.talker->bag();
        state_.salvage_held = bag.quantity_of(item_id);
        state_.salvage_quantity =
            std::min(state_.salvage_quantity, std::max(1u, state_.salvage_held));
        auto const recipe = salvage_recipe(item, state_.salvage_quantity);
        details.emplace_back(DialogSalvage{
            item_id, state_.salvage_quantity, state_.salvage_held, item.salvage_moneta,
            static_cast<std::uint64_t>(item.salvage_moneta) * state_.salvage_quantity,
            !recipe || !game::can_craft(bag, *recipe), quantity_changed});
    }
    for (auto const &choice : node.choices) {
        if (choice.action != DialogAction::Craft)
            continue;
        auto const &recipe = *game::find_recipe(choice.recipe.value());
        auto const &bag = participant(choice.customer.value())->bag();
        DialogCraft craft{.inputs = {}, .outputs = {}, .can_craft = game::can_craft(bag, recipe)};
        for (auto const &input : recipe.inputs)
            craft.inputs.push_back(
                {input.resource->keyid, bag.quantity_of(input.resource->keyid), input.quantity});
        for (auto const &output : recipe.outputs)
            craft.outputs.push_back({output.resource->keyid, output.quantity});
        details.emplace_back(std::move(craft));
    }
    state_.visible_choices.clear();
    state_.elapsed = 0.0F;
    for (std::size_t i = 0; i < node.choices.size(); ++i) {
        if (available(node.choices[i]) || node.choices[i].show_unavailable.value()) {
            state_.visible_choices.push_back(i);
        }
    }
}

Bulletin Dialog::bulletin() const
{
    return state_.target && !state_.pending_choice && !state_.bounty_index && !state_.delivery
               ? script_->nodes[state_.node_index].bulletin.value()
               : Bulletin::None;
}

std::string_view Dialog::current_node_id() const
{
    return state_.target ? std::string_view{script_->nodes[state_.node_index].id}
                         : std::string_view{};
}

DialogAction Dialog::response_action(std::size_t index) const
{
    if (index >= state_.visible_choices.size() || !response_available(index))
        return DialogAction::None;
    return script_->nodes[state_.node_index].choices[state_.visible_choices[index]].action;
}

bool Dialog::response_available(std::size_t index) const
{
    if (index >= state_.visible_choices.size())
        return index < response_count();
    return available(script_->nodes[state_.node_index].choices[state_.visible_choices[index]]);
}

std::string_view Dialog::response_id(std::size_t index) const
{
    if (index >= response_count())
        return {};
    if (index >= state_.visible_choices.size())
        return market_choices()[index - state_.visible_choices.size()];
    return script_->nodes[state_.node_index].choices[state_.visible_choices[index]].id;
}

void Dialog::clear()
{
    state_ = {};
}

DialogSystem::DialogSystem(std::filesystem::path const &catalog_path)
    : catalog_(catalog_path), initial_delay_(catalog_.settings().initial_delay)
{
}

DialogCatalog const &DialogSystem::catalog() const
{
    return catalog_;
}

Dialog const *DialogSystem::find(Character const &character) const
{
    auto const found = participant_sessions_.find(&character);
    return found == participant_sessions_.end() || !found->second->dialog.contains(character)
               ? nullptr
               : &found->second->dialog;
}

Dialog *DialogSystem::find(Character const &character)
{
    auto const found = participant_sessions_.find(&character);
    return found == participant_sessions_.end() || !found->second->dialog.contains(character)
               ? nullptr
               : &found->second->dialog;
}

std::string_view DialogSystem::dialog_id(Character const &character) const
{
    auto const found = participant_sessions_.find(&character);
    return found == participant_sessions_.end() || !found->second->dialog.contains(character)
               ? std::string_view{}
               : found->second->id;
}

bool DialogSystem::cooling_down(Character const &character) const
{
    auto const found = cooldowns_.find(character.id().value);
    return found != cooldowns_.end() && found->second > 0.0F;
}

bool DialogSystem::can_start(Character const &talker, Character const &target,
                             DialogTrigger trigger) const
{
    return eligible_rule(talker, target, trigger) != nullptr;
}

DialogRule const *DialogSystem::eligible_rule(Character const &talker, Character const &target,
                                              DialogTrigger trigger) const
{
    auto const available = [trigger](Character const &actor) {
        return actor.can_act() && !actor.reacting_to_hit() && !actor.engaged() &&
               (trigger != DialogTrigger::Nearby || !actor.in_formation());
    };
    if (&talker == &target || !available(talker) || !available(target) || find(talker) ||
        find(target) ||
        glm::distance(talker.position(), target.position()) > catalog_.settings().start_distance)
        return nullptr;
    if (trigger == DialogTrigger::Nearby &&
        (initial_delay_ > 0 || cooling_down(talker) || cooling_down(target)))
        return nullptr;
    return catalog_.match(talker, target, trigger);
}

bool DialogSystem::start(Character &talker, Character &target, DialogTrigger trigger)
{
    // A borrowed Dialog can be cleared or advanced to its end before the next system tick.
    // Retire that inactive node before installing another session for its participants.
    for (auto const *character : {&talker, &target}) {
        auto const found = participant_sessions_.find(character);
        if (found != participant_sessions_.end() && !found->second->dialog.target()) {
            auto *finished = found->second;
            auto const node = std::ranges::find_if(
                sessions_, [&](auto const &session) { return &session == finished; });
            finish(*finished);
            sessions_.erase(node);
        }
    }
    auto const *rule = eligible_rule(talker, target, trigger);
    if (!rule)
        return false;
    auto const &id = rule->dialog;
    auto const &script = catalog_.script(id);
    sessions_.push_back(
        {.id = std::string{id}, .talker = &talker, .target = &target, .dialog = Dialog{script}});
    auto &session = sessions_.back();
    try {
        participant_sessions_.emplace(&talker, &session);
        participant_sessions_.emplace(&target, &session);
        auto const &openings = rule->openings.value();
        std::size_t index = 0;
        if (openings.size() > 1) {
            bool const nearby = trigger == DialogTrigger::Nearby;
            auto const actor = nearby ? talker.id() : target.id();
            // Generic rules stagger neighbours. Named characters start with the authored first
            // line.
            auto const offset = (nearby ? rule->talker : rule->target) ? 0U : actor.value;
            index = (offset + visits_[rule][actor.value]++) % openings.size();
        }
        session.dialog.start(talker, target, openings.empty() ? script.entry : openings[index]);
    }
    catch (...) {
        participant_sessions_.erase(&talker);
        participant_sessions_.erase(&target);
        sessions_.pop_back();
        throw;
    }
    return true;
}

void DialogSystem::finish(Session &session)
{
    for (auto const *character : {session.talker, session.target})
        cooldowns_[character->id().value] = catalog_.settings().cooldown_seconds;
    participant_sessions_.erase(session.talker);
    participant_sessions_.erase(session.target);
    session.dialog.clear();
}

bool DialogSystem::interrupt(Character const &character)
{
    for (auto session = sessions_.begin(); session != sessions_.end(); ++session) {
        if (session->dialog.contains(character)) {
            finish(*session);
            sessions_.erase(session);
            return true;
        }
    }
    return false;
}

void DialogSystem::clear() noexcept
{
    participant_sessions_.clear();
    sessions_.clear();
    cooldowns_.clear();
    visits_.clear();
    ordered_.clear();
    by_x_.clear();
}

void DialogSystem::reset() noexcept
{
    clear();
    initial_delay_ = catalog_.settings().initial_delay;
    ambient_seconds_ = 0;
}

void DialogSystem::update(float delta_seconds, std::span<Character *const> characters,
                          std::span<DialogPlayer const> players, std::span<Character *const> by_x)
{
    validate_time(delta_seconds);
    double const previous = ambient_seconds_;
    ambient_seconds_ += std::max(0.0F, delta_seconds - initial_delay_);
    initial_delay_ = std::max(0.0F, initial_delay_ - delta_seconds);
    for (auto &[_, cooldown] : cooldowns_)
        cooldown = std::max(0.0F, cooldown - delta_seconds);
    std::erase_if(cooldowns_, [](auto const &entry) { return entry.second == 0.0F; });
    for (auto session = sessions_.begin(); session != sessions_.end();) {
        session->elapsed += delta_seconds;
        if (glm::distance(session->talker->position(), session->target->position()) >
                catalog_.settings().end_distance ||
            session->elapsed >= catalog_.settings().max_duration)
            session->dialog.clear();
        auto const respondent =
            std::ranges::find(players, session->dialog.respondent(), &DialogPlayer::character);
        session->dialog.update(delta_seconds, respondent == players.end(),
                               catalog_.settings().line_seconds);
        if (!session->dialog.target()) {
            finish(*session);
            session = sessions_.erase(session);
        }
        else
            ++session;
    }
    if (initial_delay_ > 0.0F)
        return;
    // Sweep an X-sorted roster to restrict searches to a nearby slab. Exact 3D distances
    // and explicit keyid ties preserve the original deterministic selection policy.
    for (auto const *character : characters)
        if (!character)
            throw Error("dialog scheduler requires non-null characters");
    if (by_x.empty()) {
        ordered_.assign(characters.begin(), characters.end());
        std::ranges::sort(ordered_, {}, &Character::id);
        characters = ordered_;
        by_x_ = ordered_;
        std::ranges::sort(by_x_, {}, [](auto const *character) { return character->position().x; });
        by_x = by_x_;
    }
    float const radius = catalog_.settings().start_distance;
    for (auto *talker : characters) {
        if (std::ranges::find(players, talker, &DialogPlayer::character) != players.end() ||
            find(*talker) || cooling_down(*talker))
            continue;
        Character *best = nullptr;
        float best_distance = radius;
        auto candidate =
            std::ranges::lower_bound(by_x, talker->position().x - radius, {},
                                     [](auto const *character) { return character->position().x; });
        for (;
             candidate != by_x.end() && (*candidate)->position().x <= talker->position().x + radius;
             ++candidate) {
            auto *target = *candidate;
            auto const player = std::ranges::find(players, target, &DialogPlayer::character);
            if (player != players.end() && !player->accepts_requests)
                continue;
            auto const distance = glm::distance(talker->position(), target->position());
            if (distance > best_distance ||
                (best && distance == best_distance && target->id().value >= best->id().value) ||
                target == talker)
                continue;
            auto const *rule = eligible_rule(*talker, *target, DialogTrigger::Nearby);
            if (!rule)
                continue;
            if (double const interval = rule->idle_chat_interval.value(); interval > 0) {
                // Fibonacci hashing spreads consecutive character IDs across the interval.
                auto const phase = (talker->id().value * 2654435769U) / 4294967296.0;
                if (std::floor(previous / interval + phase) ==
                    std::floor(ambient_seconds_ / interval + phase))
                    continue;
                auto const idle = [](Character const &actor) {
                    return actor.accepts_ambient_requests() && !actor.moving() &&
                           actor.companion_order() == CompanionOrder::None;
                };
                if (!idle(*talker) || !idle(*target))
                    continue;
                if (std::ranges::any_of(sessions_, [&](Session const &session) {
                        for (auto const *actor : {session.talker, session.target})
                            if (glm::distance(actor->position(), talker->position()) <=
                                    2 * radius ||
                                glm::distance(actor->position(), target->position()) <= 2 * radius)
                                return true;
                        return false;
                    }))
                    continue;
            }
            best = target;
            best_distance = distance;
        }
        if (best)
            start(*talker, *best, DialogTrigger::Nearby);
    }
    ordered_.clear();
    by_x_.clear();
}

} // namespace lc1

namespace lc1 {

DialogSettings const &DialogCatalog::settings() const
{
    return settings_;
}

Character *Dialog::talker() const
{
    return state_.talker;
}

Character *Dialog::target() const
{
    return state_.target;
}

bool Dialog::displaying_response() const
{
    return state_.pending_choice.has_value();
}

DialogLine Dialog::line(std::string_view dialog_id) const
{
    if (!state_.target)
        return {};
    auto const &node = script_->nodes[state_.node_index];
    DialogLine line{.dialog_id = std::string{dialog_id},
                    .node_id = node.id,
                    .choice_id = state_.pending_choice ? std::string{state_.pending_choice->id}
                                                       : std::string{},
                    .talker_id = state_.talker->id(),
                    .target_id = state_.target->id(),
                    .talker_name = state_.talker->name(),
                    .target_name = state_.target->name(),
                    .salvage_reward = state_.salvage_reward,
                    .details = state_.details,
                    .shortage = state_.delivery && !state_.quoted && !displaying_response(),
                    .instant = state_.instant};
    if (auto const *offer = current_bounty())
        line.bounty = *offer;
    if (auto const *delivery = current_delivery())
        line.details.emplace_back(*delivery);
    return line;
}

} // namespace lc1
