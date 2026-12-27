#include "lc1/game/ui/dialog-presentation.hpp"
#include "lc1/error.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/text/utf8.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <rfl/enums.hpp>
#include <rfl/yaml.hpp>

namespace lc1 {
namespace {
template <class T> T read(std::filesystem::path const &path)
{
    std::ifstream stream{path};
    if (!stream)
        throw Error("cannot open {}", path.string());
    auto data = rfl::yaml::read<T, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!data)
        throw Error("invalid {}: {}", path.string(), data.error().what());
    return std::move(*data);
}

// Compile named fields to positional fields once. Values are never parsed as templates.
void prepare(std::string &value, std::initializer_list<std::string_view> fields,
             std::u32string &glyphs, std::filesystem::path const &path)
{
    if (value.empty())
        throw Error("empty dialog text in {}", path.string());
    glyphs.append(text::decode_utf8(value));
    std::string_view rest = value;
    std::string result;
    while (!rest.empty()) {
        auto const pos = rest.find_first_of("{}");
        result += rest.substr(0, pos);
        if (pos == rest.npos)
            break;
        rest.remove_prefix(pos);
        auto const end = rest.find('}');
        auto const field = std::ranges::find(fields, rest.substr(1, end - 1));
        if (rest.front() != '{' || end == rest.npos || field == fields.end())
            throw Error("invalid placeholder in {}: {}", path.string(), value);
        result += std::format("{{{}}}", field - fields.begin());
        rest.remove_prefix(end + 1);
    }
    value = std::move(result);
}

struct Resident {
    std::uint32_t id;
    std::string original, role;
};

struct ResidentCatalog {
    std::vector<Resident> residents;
};

struct WorldNamesFile {
    std::map<std::string, std::string> signs;
    std::map<std::string, std::string> greetings;
    std::string resident;
    std::map<std::string, std::string> roles, names;
};
} // namespace

WorldNames::WorldNames(std::filesystem::path const &locale)
{
    auto const path = locale / "world.yaml";
    auto data = read<WorldNamesFile>(path);
    prepare(data.resident, {"role", "name"}, codepoints_, path);
    signs_ = std::move(data.signs);
    for (auto const &[id, text] : signs_) {
        if (text.empty())
            throw Error("empty sign {} in {}", id, path.string());
        codepoints_ += text::decode_utf8(text);
    }
    for (auto kind : {Greeting::Merchant, Greeting::Host, Greeting::Traveller, Greeting::Farmer}) {
        auto const role = rfl::enum_to_string(kind);
        auto line = data.greetings.find(role);
        if (line == data.greetings.end() || line->second.empty())
            throw Error("missing greeting {} in {}", role, path.string());
        codepoints_ += text::decode_utf8(line->second);
        greetings_.emplace(kind, std::move(line->second));
    }
    auto const catalog = read<ResidentCatalog>(locale.parent_path() / "residents.yaml");
    for (auto const &npc : catalog.residents) {
        std::string display;
        if (!npc.role.empty()) {
            auto role = data.roles.find(npc.role);
            if (role == data.roles.end() || role->second.empty())
                throw Error("missing role {} in {}", npc.role, path.string());
            display = role->second;
        }
        auto name = data.names.find(std::to_string(npc.id));
        if (name != data.names.end()) {
            display = display.empty() ? name->second
                                      : std::vformat(data.resident,
                                                     std::make_format_args(display, name->second));
        }
        if (display.empty() ||
            !residents_.emplace(CharacterId{npc.id}, Entry{npc.original, display}).second)
            throw Error("invalid resident {} in {}", npc.id, path.string());
        codepoints_ += text::decode_utf8(display);
    }
}

std::string const &WorldNames::character(CharacterId id, std::string const &original) const
{
    auto it = residents_.find(id);
    // An edited save name takes precedence over the authored translation.
    return it != residents_.end() && it->second.original == original ? it->second.display
                                                                     : original;
}

std::string const &WorldNames::character(CharacterSnapshot const &person) const
{
    return character(CharacterId{person.keyid}, person.name);
}

std::string const &WorldNames::sign(std::string const &id) const
{
    auto it = signs_.find(id);
    if (it == signs_.end())
        throw Error("unknown landmark label {}", id);
    return it->second;
}

std::string DialogPresentation::expand(std::string const &pattern, DialogLine const &line) const
{
    return std::vformat(pattern,
                        std::make_format_args(names_.character(line.talker_id, line.talker_name),
                                              names_.character(line.target_id, line.target_name),
                                              line.salvage_reward));
}

DialogPresentation::DialogPresentation(DialogCatalog const &catalog,
                                       std::filesystem::path const &locale)
    : names_(locale), line_seconds_(catalog.settings().line_seconds),
      codepoints_(names_.codepoints())
{
    auto const label_path = locale / "dialog.yaml";
    labels_ = read<Labels>(label_path);
    auto &t = labels_;
    for (auto *label : {&t.end_conversation, &t.mercenary, &t.volunteer, &t.poor, &t.empty,
                        &t.no_room, &t.changed, &t.required, &t.receive, &t.full})
        prepare(*label, {}, codepoints_, label_path);
    prepare(t.robbery, {"minutes", "trader", "raider", "x", "z", "coins", "source"}, codepoints_,
            label_path);
    prepare(t.bounty_offer, {"camp", "x", "z", "defenders", "reward"}, codepoints_, label_path);
    for (auto *label : {&t.bounty_accepted, &t.bounty_payable, &t.bounty_paid})
        prepare(*label, {"camp", "reward"}, codepoints_, label_path);
    for (auto *label : {&t.shortage, &t.delivery_ask, &t.delivery_bye, &t.bounty_ask,
                        &t.bounty_accept, &t.bounty_next, &t.bounty_previous, &t.bounty_back,
                        &t.bounty_collect, &t.bounty_unavailable})
        prepare(*label, {}, codepoints_, label_path);
    prepare(t.hunt, {"raider", "x", "z", "reward"}, codepoints_, label_path);
    prepare(t.earned, {"raider", "reward"}, codepoints_, label_path);
    prepare(t.supply, {"fee"}, codepoints_, label_path);
    prepare(t.delivery, {"quantity", "fee"}, codepoints_, label_path);
    prepare(t.delivery_withdrawn, {}, codepoints_, label_path);
    prepare(t.grain_left, {"stock"}, codepoints_, label_path);
    for (auto *label : {&t.quiet, &t.no_jobs, &t.resolved, &t.eyewitness, &t.unknown_source})
        prepare(*label, {}, codepoints_, label_path);
    prepare(t.talk, {"target_name"}, codepoints_, label_path);
    prepare(t.wages, {"weekly", "arrears"}, codepoints_, label_path);
    prepare(t.offer, {"role", "level", "bonus", "weekly"}, codepoints_, label_path);
    prepare(t.attack, {"item", "attack"}, codepoints_, label_path);
    prepare(t.renown, {"required", "current"}, codepoints_, label_path);
    prepare(t.salvage, {"item", "selected", "held", "price", "reward"}, codepoints_, label_path);
    prepare(t.input, {"item", "held", "quantity"}, codepoints_, label_path);
    prepare(t.output, {"item", "quantity"}, codepoints_, label_path);
    prepare(t.missing, {"item", "quantity"}, codepoints_, label_path);
    auto const items = read<std::map<std::string, std::string>>(locale / "items.yaml");
    for (auto const *item : game::resources) {
        auto const it = items.find(std::to_string(item->keyid));
        if (it == items.end() || it->second.empty())
            throw Error("missing item {} in {}", item->keyid, locale.string());
        items_.emplace(item->keyid, it->second);
        codepoints_.append(text::decode_utf8(it->second));
    }
    for (auto const &[id, script] : catalog.scripts()) {
        if (std::filesystem::path{id}.has_parent_path() || id.contains('\\'))
            throw Error("invalid dialog filename {}", id);
        auto const path = locale / "dialogs" / (id + ".yaml");
        auto data = read<Script>(path);
        for (auto const &node : script.nodes) {
            auto it = data.find(node.id);
            if (it == data.end())
                throw Error("missing node {} in {}", node.id, path.string());
            auto &entry = it->second;
            auto const fields = {std::string_view{"talker_name"}, std::string_view{"target_name"},
                                 std::string_view{"salvage_reward"}};
            prepare(entry.text, fields, codepoints_, path);
            for (auto const &choice : node.choices) {
                auto answer = entry.choices.find(choice.id);
                if (answer == entry.choices.end())
                    throw Error("missing choice {}.{} in {}", node.id, choice.id, path.string());
                prepare(answer->second, fields, codepoints_, path);
            }
        }
        scripts_.emplace(id, std::move(data));
    }
}

std::string DialogPresentation::talk(std::string_view target) const
{
    return std::vformat(labels_.talk, std::make_format_args(target));
}

std::string DialogPresentation::response(DialogLine const &line, std::string const &choice) const
{
    if (choice == "bounty_ask")
        return labels_.bounty_ask;
    if (choice == "bounty_accept")
        return labels_.bounty_accept;
    if (choice == "bounty_collect")
        return labels_.bounty_collect;
    if (choice == "bounty_next")
        return labels_.bounty_next;
    if (choice == "bounty_previous")
        return labels_.bounty_previous;
    if (choice == "bounty_back" || choice == "delivery_back")
        return labels_.bounty_back;
    if (choice == "delivery_ask")
        return labels_.delivery_ask;
    if (choice == "delivery_bye")
        return labels_.delivery_bye;
    return expand(scripts_.at(line.dialog_id).at(line.node_id).choices.at(choice), line);
}

std::string DialogPresentation::speech(DialogLine const &line) const
{
    if (!line.choice_id.empty())
        return response(line, line.choice_id);
    if (line.shortage)
        return labels_.shortage;
    if (line.bounty) {
        auto const &offer = *line.bounty;
        if (offer.status == DialogBounty::Status::Unavailable)
            return labels_.bounty_unavailable;
        if (offer.status != DialogBounty::Status::Offered) {
            auto const &text =
                offer.status == DialogBounty::Status::Payable ? labels_.bounty_payable
                : offer.status == DialogBounty::Status::Paid  ? labels_.bounty_paid
                                                              : labels_.bounty_accepted;
            return std::vformat(text, std::make_format_args(offer.camp, offer.reward));
        }
        auto const x = std::lround(offer.x), z = std::lround(offer.z);
        return std::vformat(labels_.bounty_offer,
                            std::make_format_args(offer.camp, x, z, offer.defenders, offer.reward));
    }
    // A delivery quote is a complete answer, independent of the merchant's scripted greeting.
    std::string result;
    if (std::ranges::none_of(line.details, [](auto const &detail) {
            return std::holds_alternative<DialogDelivery>(detail);
        }))
        result = expand(scripts_.at(line.dialog_id).at(line.node_id).text, line);
    auto const &t = labels_;
    auto append = [&](std::string_view pattern, auto const &...values) {
        if (!result.empty())
            result += '\n';
        result += std::vformat(pattern, std::make_format_args(values...));
    };
    for (auto const &detail : line.details) {
        std::visit(
            [&](auto const &d) {
                using T = std::remove_cvref_t<decltype(d)>;
                if constexpr (std::same_as<T, DialogBulletin>) {
                    if (d.topic == Bulletin::News) {
                        if (d.incident) {
                            auto const &r = *d.incident;
                            append(t.robbery, r.minutes_ago,
                                   names_.character(r.trader, r.trader_name),
                                   names_.character(r.raider, r.raider_name), std::lround(r.x),
                                   std::lround(r.z), r.stolen,
                                   r.source == line.target_id ? t.eyewitness
                                   : r.source.value ? names_.character(r.source, r.source_name)
                                                    : t.unknown_source);
                            if (!r.bounty)
                                append(t.resolved);
                        }
                        else
                            append(t.quiet);
                        if (d.grain)
                            append(t.grain_left, *d.grain);
                    }
                    else {
                        if (d.incident) {
                            auto const &r = *d.incident;
                            auto const &name = names_.character(r.raider, r.raider_name);
                            if (r.earned)
                                append(t.earned, name, r.bounty);
                            else
                                append(t.hunt, name, std::lround(r.x), std::lround(r.z), r.bounty);
                        }
                        if (d.delivery_fee)
                            append(t.supply, d.delivery_fee);
                        else if (!d.incident)
                            append(t.no_jobs);
                    }
                }
                else if constexpr (std::same_as<T, DialogDelivery>) {
                    if (d.fee)
                        append(t.delivery, d.quantity, d.fee);
                    else
                        append(t.delivery_withdrawn);
                }
                else if constexpr (std::same_as<T, DialogWages>)
                    append(t.wages, d.weekly, d.arrears);
                else if constexpr (std::same_as<T, DialogRecruitment>) {
                    auto const &terms = d.terms;
                    append(t.offer,
                           terms.type == ServiceType::Mercenary ? t.mercenary : t.volunteer,
                           d.level, terms.signing_bonus, terms.weekly_wage);
                    if (d.weapon)
                        append(t.attack, items_.at(d.weapon->item), d.weapon->attack);
                    if (d.renown < terms.minimum_renown)
                        append(t.renown, terms.minimum_renown, d.renown);
                    else if (!d.affordable)
                        append(t.poor);
                }
                else if constexpr (std::same_as<T, DialogSalvage>) {
                    if (!d.held)
                        append(t.empty);
                    else {
                        append(t.salvage, items_.at(d.item), d.selected, d.held, d.price, d.reward);
                        if (d.capacity_exceeded)
                            append(t.no_room);
                    }
                    if (d.quantity_changed)
                        append(t.changed);
                }
                else if constexpr (std::same_as<T, DialogCraft>) {
                    append(t.required);
                    bool missing = false;
                    for (auto const &input : d.inputs) {
                        result += std::vformat(t.input,
                                               std::make_format_args(items_.at(input.item),
                                                                     input.held, input.quantity)) +
                                  "; ";
                        missing |= input.held < input.quantity;
                    }
                    append(t.receive);
                    for (auto const &output : d.outputs)
                        result +=
                            std::vformat(t.output, std::make_format_args(items_.at(output.item),
                                                                         output.quantity)) +
                            "; ";
                    if (!d.can_craft) {
                        for (auto const &input : d.inputs)
                            if (input.held < input.quantity)
                                append(t.missing, items_.at(input.item),
                                       input.quantity - input.held);
                        if (!missing)
                            append(t.full);
                    }
                }
            },
            detail);
    }
    return result;
}
} // namespace lc1
