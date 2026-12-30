#include "lc1/game/ui/game-ui.hpp"

#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "panel.hpp"
#include <format>

namespace lc1 {
void GameUi::campaign_panel(GameUiContext const &info, GameUiActions &actions) const
{
    using enum SocialAction;
    auto const &messages = info.presentation.dialogs(language_);
    auto const &names = messages.names();
    auto const &world = info.world;
    auto const &actor = world.player(info.player_id);
    auto const &state = *world.campaign;
    auto const &view = *world.players.at(info.player_id).campaign;
    auto const &text = text_.campaign;
    auto command = [&](char const *label, SocialAction action, unsigned target, unsigned item = 0) {
        ImGui::PushID(static_cast<int>(target));
        ImGui::PushID(static_cast<int>(item));
        if (ImGui::SmallButton(label))
            actions.social = SocialRequest{action, target, item};
        ImGui::PopID();
        ImGui::PopID();
    };
    ImGui::Text("Moneta  %u", actor.bag.quantity_of(game::moneta.keyid));
    if (view.escape) {
        command(format_text(text.escape, Campaign::max_escape_cost).c_str(), Escape, actor.keyid);
    }
    else if (auto horse = state.horse_for(actor.keyid)) {
        ImGui::SameLine();
        if (horse->dead())
            ImGui::TextDisabled("%s", text.horse_killed.c_str());
        else {
            show_text(text.horse_health, horse->hp(), Horse::max_health);
            if (horse->rider && view.ride)
                command(text.dismount.c_str(), Ride, actor.keyid);
            else if (!horse->rider) {
                auto distance = glm::distance(actor.pose.position(), horse->position());
                show_text(text.horse_position, distance, horse->x, horse->z);
                if (view.ride) {
                    ImGui::SameLine();
                    command(text.mount.c_str(), Ride, actor.keyid);
                }
            }
        }
    }
    ImGui::SeparatorText(text.markets.c_str());
    for (auto const &m : view.markets) {
        auto const &v = world.character({m.vendor});
        auto const distance = glm::distance(actor.pose.position(), v.pose.position());
        ImGui::Text("%s   %.0f m   X %.0f   Z %.0f", names.character(v).c_str(), distance,
                    v.pose.position().x, v.pose.position().z);
        if (!m.accessible)
            continue;
        ImGui::PushID(static_cast<int>(m.vendor));
        if (m.buy_horse)
            command(format_text(text.buy_horse, Campaign::horse_price).c_str(), BuyHorse, m.vendor);
        if (m.buy_land)
            command(format_text(text.buy_farm, Holding::land_price).c_str(), PurchaseLand,
                    m.vendor);
        if (m.expand) {
            show_text(text.fields, m.fields, m.harvest);
            command(format_text(text.expand, Holding::wood_per_field).c_str(), ExpandFarm,
                    m.vendor);
            if (m.harvest) {
                ImGui::SameLine();
                command(text.harvest.c_str(), Harvest, m.vendor);
            }
        }
        if (m.delivery) {
            command(format_text(text.delivery, Holding::delivery_quantity, m.delivery).c_str(),
                    Deliver, m.vendor);
        }
        if (!ImGui::TreeNodeEx((text.trade + "###trade_items").c_str(),
                               ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PopID();
            continue;
        }
        ImGui::TextDisabled(
            "%s",
            format_text(text.capacity, (actor.bag.max_weight() - actor.bag.total_weight()) / 1000.)
                .c_str());
        if (ImGui::BeginTable("trade", 6,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableSetupColumn(text.item.c_str(), ImGuiTableColumnFlags_WidthStretch, 2);
            ImGui::TableSetupColumn(text.stock.c_str());
            ImGui::TableSetupColumn(text.carried.c_str());
            ImGui::TableSetupColumn(text.per_trade.c_str());
            ImGui::TableSetupColumn(text.buy.c_str());
            ImGui::TableSetupColumn(text.sell.c_str());
            ImGui::TableHeadersRow();
            for (auto const &[id, held, stock, price] : m.items) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(messages.item_name(id).c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%u", stock);
                ImGui::TableNextColumn();
                ImGui::Text("%u", held);
                ImGui::TableNextColumn();
                ImGui::Text("%u", price.quantity);
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(stock < price.quantity);
                command(format_text(text.buy_price, price.buy).c_str(), Buy, m.vendor, id);
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(held < price.quantity);
                command(format_text(text.sell_price, price.sell).c_str(), Sell, m.vendor, id);
                ImGui::EndDisabled();
            }
            ImGui::EndTable();
        }
        ImGui::TreePop();
        ImGui::PopID();
    }
    for (auto id : view.ransoms) {
        ImGui::TextUnformatted(names.character(world.character({id})).c_str());
        ImGui::SameLine();
        command(format_text(text.ransom, Campaign::ransom_fee).c_str(), Ransom, id);
    }
    ImGui::SeparatorText(text.outposts.c_str());
    ImGui::TextWrapped("%s", text.bounty_hint.c_str());
    if (ImGui::BeginTable("camps", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(text.camp.c_str());
        ImGui::TableSetupColumn(text.raiders.c_str());
        ImGui::TableSetupColumn(text.control.c_str());
        ImGui::TableSetupColumn(text.bounty.c_str());
        ImGui::TableSetupColumn(text.contract.c_str());
        ImGui::TableHeadersRow();
        for (auto const &camp : view.camps) {
            auto const count = camp.defenders;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("#%u   (%.0f, %.0f)", camp.party, camp.center.x, camp.center.y);
            ImGui::TableNextColumn();
            ImGui::Text("%u", count);
            ImGui::TableNextColumn();
            if (camp.ruler == actor.party_id)
                ImGui::TextColored(accent, "%s", text.your_party.c_str());
            else if (camp.ruler)
                show_text(text_.character.party_id, camp.ruler);
            else
                ImGui::TextUnformatted((count ? text.bandits : text.vacant).c_str());
            ImGui::TableNextColumn();
            if (camp.reward)
                ImGui::Text("%u", camp.reward);
            ImGui::TableNextColumn();
            if (camp.accepted)
                ImGui::TextColored(accent, "%s", text.accepted.c_str());
            if (camp.claim == ActionResult::Done)
                command(text.claim.c_str(), Claim, camp.party);
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText(text.nearby.c_str());
    for (auto const &entry : view.nearby) {
        auto const target = entry.id;
        auto const &other = world.character({target});
        auto const &report = entry.report;
        bool down = entry.wounded;
        if (!ImGui::CollapsingHeader(std::format("{}{}  Lv.{}  {:.0f} HP###near{}",
                                                 other.dead ? text.corpse.c_str()
                                                 : down     ? text.wounded.c_str()
                                                            : "",
                                                 names.character(other), other.level, other.health,
                                                 target)
                                         .c_str()))
            continue;
        if (report) {
            show_text(text.trust, report->trust);
            if (report->camp)
                show_text(text.victory, report->camp);
        }
        if (entry.capture)
            command(text.capture.c_str(), Capture, target);
        if (entry.tend)
            command(text.treat.c_str(), Tend, target);
        for (auto const &[id, qty] : entry.items) {
            if (entry.supply)
                command(format_text(text.give, messages.item_name(id)).c_str(), Supply, target, id);
            else
                command(format_text(text.loot, messages.item_name(id), qty).c_str(), Loot, target,
                        id);
        }
    }
}
} // namespace lc1
