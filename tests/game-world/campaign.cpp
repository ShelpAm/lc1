#include "game-world/fixture.hpp"
#include "lc1/error.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/dialog-choice.hpp"
#include <initializer_list>
#include <source_location>

namespace tests {
using namespace lc1;

namespace {
struct Expedition {
    TestSaveSlot slot;
    SerializedWorld data = Save{slot.directory()}.data();

    Expedition()
    {
        data.session.example = 0;
        data.session.campaign = Campaign{.hour = 9,
                                         .markets = {{100025, 0, 0, 0, 0}},
                                         .camps = {},
                                         .reports = {},
                                         .wounded = {},
                                         .horses = {}};
        for (auto &c : data.characters) {
            c.companion_order = CompanionOrder::None;
            if (c.keyid == 1)
                c.bag = {{1, 50}, {2, 2}};
            if (c.keyid == 100025) {
                c.main_hand = 1001;
                c.bag = {{1, 15}, {10, 3}, {1001, 1}};
            }
        }
    }

    GameWorld start()
    {
        Save::write(slot.directory(), data);
        SimulationSettings settings;
        settings.world.seconds_per_hour = 1;
        return GameWorld{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    }
};

void order(GameWorld &w, SocialAction a, unsigned y = 100025, unsigned item = 0)
{
    w.update(.01F, {{PlayerId{1}, {.social = SocialRequest{a, y, item}}}});
}

void reply(GameWorld &world, std::string_view choice, PlayerId id = {1})
{
    auto const *dialog = world.dialogs().find(world.player(id));
    check(dialog, "the merchant conversation remains open");
    world.update(0, {{id, {.response_index = response_index(*dialog, choice)}}});
}

void reply_and_advance(GameWorld &world, std::string_view choice, PlayerId id = {1})
{
    reply(world, choice, id);
    auto const frame = capture_world(world);
    auto const &player = frame.players.at(id);
    auto const &line = frame.player(id).speech;
    check(player.dialog && player.dialog->speaker == player.character_id &&
              player.dialog->responses.empty() && line && line->choice_id == choice,
          "the player speaks the selected reply before the merchant takes another turn");
    world.update(0, {{id, {.advance_dialog = true}}});
}

void greet_vendor(GameWorld &world, unsigned vendor)
{
    auto &actor = world.player({1});
    auto const coins = actor.bag().quantity_of(game::moneta.keyid);
    actor.set_body_direction(world.character({vendor}).position() - actor.position());
    world.update(0, {{PlayerId{1}, {.interact = true}}});
    auto const *dialog = world.dialogs().find(actor);
    check(dialog && dialog->target()->id().value == vendor,
          "F starts a conversation with the intended vendor");
    check(actor.bag().quantity_of(game::moneta.keyid) == coins,
          "greeting a merchant never pays a bounty");
}

void talk_to_vendor(GameWorld &world, unsigned vendor, unsigned expected_payment = 0,
                    std::initializer_list<std::string_view> replies = {})
{
    greet_vendor(world, vendor);
    auto const &bag = world.player({1}).bag();
    auto const coins = bag.quantity_of(game::moneta.keyid);
    for (auto choice : replies) {
        reply_and_advance(world, choice);
        check(bag.quantity_of(game::moneta.keyid) ==
                  coins + (choice == "bounty_collect" ? expected_payment : 0),
              "only explicitly collecting the selected bounty pays the player");
    }
    world.update(0, {{PlayerId{1}, {.interact = true}}});
    check(bag.quantity_of(game::moneta.keyid) == coins + expected_payment,
          "ending a conversation never changes the payment");
}

Quest const &journal_entry(GameWorld const &world, unsigned actor, QuestKind kind, unsigned target,
                           std::initializer_list<QuestStage> stages,
                           std::source_location where = std::source_location::current())
{
    auto const &journal = world.campaign()->journal.value();
    auto matches = [&](Quest const &q) {
        return q.actor == actor && q.kind == kind && q.target == target;
    };
    check(std::ranges::count_if(journal, matches) == 1, "one entry for this character and job",
          where);
    auto const &entry = *std::ranges::find_if(journal, matches);
    check(std::ranges::equal(entry.notes, stages, {}, &QuestNote::stage),
          "the journal preserves every change of stage in order, without duplicates", where);
    return entry;
}
} // namespace

void rejected_load()
{
    Expedition game;
    game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 14};
    auto world = game.start();
    auto other = game.data;
    other.continent = {"prototype", 1};
    other.session.southfield.reset();
    other.session.campaign.reset();
    TestSaveSlot alternate;
    Save::write(alternate.directory(), other);
    Save save{alternate.directory()};
    bool rejected = false;
    try {
        world.load(save);
    }
    catch (Error const &) {
        rejected = true;
    }
    check(rejected && world.local_hour() == 14 && world.campaign() &&
              world.campaign()->hour == 14 && world.snapshot().session.southfield,
          "a different continent is rejected before any part of the world is replaced");
}

void protected_vendor()
{
    Expedition game;
    game.data.session.southfield = Southfield{100026, 100027, 100028, 2, 9};
    auto &v = *game.data.session.southfield;
    v.courier = 100025;
    v.quotes.value().push_back({100025, 2, 7, 9});
    auto world = game.start();
    check(!world.remove_npc({100025}), "market vendors cannot be removed");
    auto current = world.snapshot().session.southfield;
    check(current->courier.value() == 100025 && current->quotes.value().size() == 1,
          "a rejected removal preserves the courier and their report");
}

void campaign_clock()
{
    Expedition game;
    game.data.session.southfield.reset();
    game.data.session.campaign->hour = 14;
    auto world = game.start();
    check(world.local_hour() == 14, "legacy campaign time is used when the village is absent");
    world.update(5.F, {});
    check(world.local_hour() == 19 && world.campaign()->hour == 19,
          "all systems see the same elapsed interval");
    Save::write(game.slot.directory(), world.snapshot());
    world.load(Save{game.slot.directory()});
    check(world.local_hour() == 19 && capture_world(world).world_hours == 19,
          "campaign-only reload keeps world time");
    world.set_local_hour(21);
    world.update(.25F, {});
    check(world.local_hour() == 21 && world.campaign()->hour == 21,
          "an absolute tick endpoint is not advanced twice");
}

void calendar_without_services()
{
    Expedition game;
    game.data.session.southfield.reset();
    game.data.session.campaign.reset();
    auto world = game.start();
    auto start = world.local_hour();
    world.update(5, {});
    Save::write(game.slot.directory(), world.snapshot());
    world.load(Save{game.slot.directory()});
    check(world.local_hour() == start + 5,
          "world time persists independently of optional services");
}

void campaign_catchup()
{
    for (int n : {1, 48}) {
        Expedition game;
        auto &state = *game.data.session.campaign;
        std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid)->raid_zone =
            RaidZone{0, 64, 7};
        state.camps = {{3, 0, 0, 0, 0}};
        state.markets.front().grain_base = 5;
        auto w = game.start();
        auto count = w.characters().size();
        for (int i = 0; i < n; i++)
            w.update(48.F / n, {});
        check(w.character({100025}).bag().quantity_of(game::grain.keyid) == 1 &&
                  w.campaign()->camps.front().hours == 0 && w.characters().size() == count + 2,
              "two elapsed days settle two market consumptions and two reinforcements");
    }
}

void market_recovery_clock()
{
    for (double recovery : {2., 5.}) {
        Expedition game;
        game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
        game.data.session.campaign->wounded = {{100025, 0, recovery}};
        auto &host = *std::ranges::find(game.data.characters, 100026U, &SerializedCharacter::keyid);
        host.bag = {{game::moneta.keyid, 10}};
        auto world = game.start();
        world.set_local_hour(16);
        world.update(0, {});
        check(!world.character({100025}).wounded() &&
                  world.character({100026}).bag().quantity_of(game::meal.keyid) ==
                      (recovery == 2 ? 2U : 0U),
              "noon procurement depends on recovery before noon, not the final state at 16:00");
    }
}

void approach_greeting()
{
    Expedition game;
    auto world = game.start();
    constexpr PlayerId player{1};
    auto &visitor = world.player(player);
    auto const &merchant = world.character({100025});
    auto const &settings = world.dialogs().catalog().settings();
    auto const view = [&] { return capture_world(world).players.at(player); };
    world.update(0, {{player, {.view = {.keyboard_enabled = true}}}});
    auto const first = view();
    check(first.interaction_target == merchant.id() && first.greeting == Greeting::Merchant &&
              !first.dialog && world.campaign()->journal.value().empty(),
          "a nearby merchant greets the visitor without opening dialogue or recording a job");
    world.update(settings.line_seconds * .5F, {});
    check(glm::dot(merchant.body_heading(), visitor.position() - merchant.position()) > 0,
          "the idle speaker turns to the visitor");
    world.update(settings.line_seconds, {});
    check(view().greeting == Greeting::None, "the short greeting expires while standing nearby");
    visitor.set_body_direction({0, 0, 1});
    world.update(0, {});
    visitor.set_body_direction({0, 0, -1});
    world.update(0, {});
    check(view().greeting == Greeting::None, "turning back does not repeat a greeting");
    visitor.move(world.continent(), {0, 0, settings.end_distance});
    world.update(0, {});
    visitor.move(world.continent(), {0, 0, -settings.end_distance});
    world.update(0, {});
    check(view().greeting == Greeting::Merchant, "returning to the merchant starts a new visit");
    world.update(0, {{player, {.view = {.keyboard_enabled = true}, .interact = true}}});
    auto const active = view();
    check(active.greeting == Greeting::None && active.dialog &&
              active.dialog->speaker == merchant.id(),
          "F replaces the greeting immediately with the merchant's dialogue");
}

void market_entry_points()
{
    for (bool dialog : {false, true}) {
        Expedition game;
        game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
        game.data.session.campaign->markets.front().grain_base = 5;
        auto &v = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
        v.bag = {{1, 15}, {10, 1}};
        Save::write(game.slot.directory(), game.data);
        GameWorld world{Save{game.slot.directory()}, fixtures / "dialogs/southfield.yaml",
                        fixtures};
        constexpr PlayerId id{1};
        auto const &actor = world.player(id);
        auto trade = [&](bool buy) {
            if (!dialog) {
                order(world, buy ? SocialAction::Buy : SocialAction::Sell, 100025,
                      game::grain.keyid);
                return;
            }
            if (!world.dialogs().find(actor))
                world.update(0, {{id, {.interact = true}}});
            auto const *d = world.dialogs().find(actor);
            check(d && d->target()->id().value == 100025,
                  "the customer addresses the same merchant");
            world.update(
                .02F,
                {{id, {.response_index = response_index(*d, buy ? "BuyGrain" : "SellGrain")}}});
        };
        trade(true);
        if (dialog) {
            auto const &service = world.players().at(id).service;
            check(service && service->price == 6 && service->buyback == 5,
                  "the dialogue HUD receives both prices from the market");
        }
        check(actor.bag().quantity_of(1) == 44 && actor.bag().quantity_of(10) == 1 &&
                  world.campaign()->reports.size() == 1 &&
                  world.campaign()->reports.front().trust == 1,
              "both entry points charge the configured last-sack price and award trust");
        trade(true);
        check(actor.bag().quantity_of(1) == 44 && world.campaign()->reports.front().trust == 1,
              "a refused purchase cannot charge or grant trust");
        trade(false);
        check(actor.bag().quantity_of(1) == 49 && actor.bag().quantity_of(10) == 0 &&
                  world.campaign()->reports.front().trust == 2,
              "the same buyback and trust rules apply");
        world.set_local_hour(18);
        world.update(0, {});
        check(!capture_world(world).players.at(id).campaign->markets.front().accessible,
              "the market closes at the published tick boundary");
        trade(true);
        check(actor.bag().quantity_of(1) == 49 && actor.bag().quantity_of(10) == 0 &&
                  world.campaign()->reports.front().trust == 2,
              "closed markets reject both entry points without side effects");
    }
}

void competing_buyers()
{
    Expedition game;
    game.data.session.players = {{1, 1}, {2, 2}};
    auto &v = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
    v.bag = {{1, 15}, {10, 1}};
    auto &second = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    second.x = 1;
    second.bag = {{1, 10}};
    auto w = game.start();
    auto before = capture_world(w);
    auto offered = [](WorldSnapshot const &s, PlayerId player) {
        auto const &m = s.players.at(player).campaign->markets.front();
        auto it = std::ranges::find(m.items, game::grain.keyid, &MarketView::Item::id);
        return it != m.items.end() && it->stock == 1 && it->price.buy == 3;
    };
    check(offered(before, {1}) && offered(before, {2}), "both players see the last sack");
    auto buy = SocialRequest{SocialAction::Buy, 100025, game::grain.keyid};
    w.update(.05F, {{PlayerId{1}, {.social = buy}}, {PlayerId{2}, {.social = buy}}});
    auto after = capture_world(w);
    check(w.character({1}).bag().quantity_of(10) == 1 &&
              w.character({2}).bag().quantity_of(1) == 10 &&
              after.players.at({2}).feedback.result == ActionResult::Stock &&
              !offered(after, {2}) && offered(before, {2}),
          "only the first buyer pays and the previous offer stays immutable");
}

void fallen_defenders()
{
    Expedition game;
    std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid)->raid_zone =
        RaidZone{0, 64, 7};
    game.data.session.campaign->camps = {{3, 0, 0, 0, 0}};
    for (auto &c : game.data.characters)
        if (c.party == 3)
            c.fall = Fall{1.3F, 0, 0};
    auto world = game.start();
    auto snapshot = capture_world(world);
    auto const &camp = snapshot.players.at({1}).campaign->camps.front();
    check(camp.defenders == 5 && camp.reward == 15 && camp.claim != ActionResult::Done,
          "the published defenders, bounty and claim all include unseated riders");
    order(world, SocialAction::Claim, 3);
    check(!world.campaign()->camps.front().ruler,
          "falling from a horse does not defeat a garrison");
}

void shop_sign()
{
    Expedition game;
    auto &stall = game.data.session.campaign->markets.front();
    stall.sign = "test_stall";
    stall.grain_base = 4;
    game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    auto &v = *std::ranges::find(game.data.characters, stall.vendor, &SerializedCharacter::keyid);
    v.x = 38;
    v.z = 30;
    v.bag = {{game::moneta.keyid, 10}, {game::grain.keyid, 1}};
    auto &customer = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    customer.x = v.x;
    customer.z = v.z + 2;
    auto world = game.start();
    auto read = [&] {
        auto snapshot = capture_world(world);
        auto const &m = snapshot.players.at({1}).campaign->markets.front();
        check(m.vendor == v.keyid && m.sign.has_value(), "the sign belongs to its vendor");
        return m;
    };
    auto before = read();
    auto grain = [&](MarketView const &market) {
        auto it = std::ranges::find(market.items, game::grain.keyid, &MarketView::Item::id);
        check(it != market.items.end(), "the featured item remains listed even when sold out");
        return *it;
    };
    auto quote = grain(before);
    check(before.sign->open && quote.stock == 1 && before.sign->featured == game::grain.keyid &&
              quote.price.buy == 5 && quote.price.sell == 4,
          "the sign quotes the last sack");
    auto point = before.sign->base + glm::vec3{0, 1.4F, 0};
    WorldCollision collision{world.continent()};
    check(collision.segment_blocked(point + glm::vec3{0, 0, 1}, point - glm::vec3{0, 0, 1}, 0) &&
              !collision.can_stand(before.sign->base, .25F, 1.8F),
          "the physical panel blocks sight and walking");
    order(world, SocialAction::Buy, v.keyid, game::grain.keyid);
    check(grain(read()).stock == 0 && world.player({1}).bag().quantity_of(game::moneta.keyid) == 45,
          "the purchase and the sold-out sign agree");
    check(world.player({1}).bag().remove(game::grain, 1) && grain(read()).price.sell == 4,
          "an empty stall keeps its buyback quote after the buyer uses the last sack");
    Save::write(game.slot.directory(), world.snapshot());
    world.load(Save{game.slot.directory()});
    world.set_local_hour(18);
    world.update(0, {});
    auto closed = read();
    check(!closed.sign->open && closed.items.empty(), "the same vendor sign closes after reload");
}

void shop_sign_catalog()
{
    Expedition game;
    auto &stall = game.data.session.campaign->markets.front();
    stall.sign = "test_stall";
    stall.materials.value() = {{game::arrow.keyid, 7, 4, 2}};
    auto &vendor =
        *std::ranges::find(game.data.characters, stall.vendor, &SerializedCharacter::keyid);
    vendor.x = 38;
    vendor.z = 30;
    vendor.bag.push_back({game::arrow.keyid, 21});
    auto &actor = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    actor.x = 36;
    actor.z = 36;
    auto world = game.start();
    auto snapshot = capture_world(world);
    auto const &m = snapshot.players.at({1}).campaign->markets.front();
    check(m.sign && m.sign->open && !m.accessible,
          "a customer can read the sign before reaching the counter");
    auto arrows = std::ranges::find(m.items, game::arrow.keyid, &MarketView::Item::id);
    check(arrows != m.items.end() && arrows->stock == 21 && arrows->price.quantity == 7 &&
              arrows->price.buy == 4 && arrows->price.sell == 2 &&
              std::ranges::contains(m.items, game::sword.keyid, &MarketView::Item::id) &&
              std::ranges::contains(m.items, game::grain.keyid, &MarketView::Item::id) &&
              std::ranges::contains(m.items, game::wood.keyid, &MarketView::Item::id),
          "the full sign includes weapons, supply bundles, grain and the customer's sale items");
    order(world, SocialAction::Buy, stall.vendor, game::arrow.keyid);
    check(world.players().at({1}).feedback.result == ActionResult::Distance &&
              !world.player({1}).bag().quantity_of(game::arrow.keyid),
          "reading an offer cannot authorize a purchase from outside trade range");
}

void shop_sign_binding()
{
    Expedition game;
    auto world = game.start();
    check(!capture_world(world).players.at({1}).campaign->markets.front().sign,
          "a legacy merchant without a sign can still trade");
    auto &markets = game.data.session.campaign->markets;
    markets.front().sign = "unknown";
    for (bool duplicate : {false, true}) {
        if (duplicate) {
            markets.front().sign = "test_stall";
            markets.push_back({100026, 0, 0, 0, 0});
            markets.back().sign = "test_stall";
        }
        Save::write(game.slot.directory(), game.data);
        Save save{game.slot.directory()};
        bool rejected = false;
        try {
            world.load(save);
        }
        catch (Error const &e) {
            rejected = std::string_view(e.what()).contains("shop sign");
        }
        check(rejected && world.campaign()->markets.front().sign.value().empty(),
              "a missing or shared sign cannot replace the current merchant");
    }
}

void merchant_signs()
{
    GameWorld world{Save{"runtime/server/saves/01"}, "runtime/server/dialogs/catalog.yaml",
                    "runtime/server"};
    auto const &signs = world.continent().shop_signs();
    check(world.campaign() && !signs.empty(), "the shipped markets have physical signs");
    WorldCollision collision{world.continent()};
    for (auto const &m : world.campaign()->markets) {
        auto const &sign = signs.at(m.sign.value());
        auto const &merchant = world.character({m.vendor});
        auto const counter = merchant.position() + glm::vec3{0, 1.5F, 0};
        check(glm::distance(merchant.position(), sign.base) < 4 &&
                  !collision.segment_blocked(counter, counter + glm::vec3{0, 0, 2}, 0),
              "each sign stands beside its merchant and keeps the approach clear");
    }
}

void material_trade()
{
    Expedition game;
    auto &market = game.data.session.campaign->markets.front();
    market.materials.value() = {{game::arrow.keyid, 7, 4, 2}};
    auto w = game.start();
    auto &seller = w.character({market.vendor});
    check(seller.bag().add(game::arrow, 10) && seller.bag().add(game::iron, 1),
          "give the merchant a listed and an unlisted material");
    auto snapshot = capture_world(w);
    auto const &items = snapshot.players.at({1}).campaign->markets.front().items;
    auto find = [&](unsigned id) { return std::ranges::find(items, id, &MarketView::Item::id); };
    auto arrows = find(game::arrow.keyid);
    check(arrows != items.end() && arrows->stock == 10 && arrows->price.quantity == 7 &&
              arrows->price.buy == 4 && arrows->price.sell == 2 &&
              find(game::iron.keyid) == items.end() && find(game::moneta.keyid) == items.end(),
          "the offer quotes a whole bundle and omits currency and unauthorised stock");
    auto const &customer = w.player({1});
    order(w, SocialAction::Buy, market.vendor, game::arrow.keyid);
    check(customer.bag().quantity_of(game::arrow.keyid) == 7 &&
              seller.bag().quantity_of(game::arrow.keyid) == 3 &&
              customer.bag().quantity_of(game::moneta.keyid) == 46 &&
              seller.bag().quantity_of(game::moneta.keyid) == 19 &&
              w.campaign()->reports.front().trust == 1,
          "one price and one trust increase apply to the whole bundle");
    order(w, SocialAction::Buy, market.vendor, game::arrow.keyid);
    check(w.players().at({1}).feedback.result == ActionResult::Stock,
          "an incomplete bundle cannot be sold");
    order(w, SocialAction::Buy, market.vendor, game::iron.keyid);
    order(w, SocialAction::Sell, market.vendor, game::moneta.keyid);
    check(seller.bag().quantity_of(game::iron.keyid) == 1 &&
              customer.bag().quantity_of(game::moneta.keyid) == 46 &&
              customer.bag().quantity_of(game::arrow.keyid) == 7 &&
              w.campaign()->reports.front().trust == 1,
          "the command path also refuses unlisted trades without altering the bags or trust");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    order(w, SocialAction::Sell, market.vendor, game::arrow.keyid);
    check(w.player({1}).bag().quantity_of(game::moneta.keyid) == 48 &&
              !w.player({1}).bag().quantity_of(game::arrow.keyid) &&
              w.character({market.vendor}).bag().quantity_of(game::arrow.keyid) == 10 &&
              w.campaign()->reports.front().trust == 2,
          "selling a bundle after reload returns the original inventory");
}

void material_capacity()
{
    Expedition game;
    auto &market = game.data.session.campaign->markets.front();
    market.materials.value() = {{game::arrow.keyid, 10, 2, 1}};
    auto w = game.start();
    auto &bag = w.player({1}).bag();
    bag = game::Bag{200};
    auto &vendor = w.character({market.vendor}).bag();
    check(bag.add(game::moneta, 2) && vendor.add(game::arrow, 10),
          "prepare a buyer with space for only part of the bundle");
    order(w, SocialAction::Buy, market.vendor, game::arrow.keyid);
    check(w.players().at({1}).feedback.result == ActionResult::Capacity &&
              bag.quantity_of(game::moneta.keyid) == 2 && !bag.quantity_of(game::arrow.keyid) &&
              vendor.quantity_of(game::arrow.keyid) == 10 &&
              vendor.quantity_of(game::moneta.keyid) == 15 && w.campaign()->reports.empty(),
          "no partial payment or delivery if a bundle does not fit");
}

void campaign_market()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    order(w, SocialAction::Buy, 100025, 1001);
    check(p.bag().quantity_of(1001) == 1 && v.bag().quantity_of(1) == 21,
          "merchant exchanges sword for gold");
    order(w, SocialAction::Sell, 100025, 1001);
    check(v.bag().quantity_of(1001) == 1 && p.bag().quantity_of(1) == 49,
          "merchant buys sword back");
    order(w, SocialAction::PurchaseLand);
    order(w, SocialAction::ExpandFarm);
    for (int i = 0; i < 121; ++i)
        w.update(.1F, {});
    order(w, SocialAction::Harvest);
    check(w.campaign()->markets.front().harvest == 1 && p.bag().quantity_of(10) == 1,
          "two fields produce two sacks in twelve hours");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    check(w.campaign()->markets.front().owner == 1 && w.campaign()->reports.front().trust == 2,
          "land and reputation survive reload");
}

void campaign_loot()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    v.take_damage(v.health().maximum());
    order(w, SocialAction::Loot, 100025, 1001);
    order(w, SocialAction::Loot, 100025, 1001);
    order(w, SocialAction::Loot, 100025, 1001);
    check(!v.loadout().main_hand() && !v.bag().quantity_of(1001) && p.bag().quantity_of(1001) == 2,
          "cannot take same sword twice");
}

void campaign_horse()
{
    Expedition game;
    auto w = game.start();
    order(w, SocialAction::BuyHorse);
    order(w, SocialAction::Ride);
    check(w.campaign()->horses.front().rider == 1, "mount purchased horse");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &p = w.player(PlayerId{1});
    auto start = p.position();
    update_world(w, .2F, {.player_intent = {.move = {1, 0}}});
    check(glm::distance(p.position(), start) > p.walk_speed() * .3F,
          "rider travels faster after reload");
    order(w, SocialAction::Ride);
    auto const parked = w.campaign()->horses.front();
    check(!parked.rider && glm::distance(p.position(), parked.position()) > .7F,
          "dismount beside horse");
    auto away = glm::normalize(p.position() - parked.position());
    p.move(w.continent(), away * 3.F);
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider &&
              glm::distance(p.position(), parked.position()) > Horse::reach,
          "cannot mount from a distance");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &walker = w.player(PlayerId{1});
    auto const restored = w.campaign()->horses.front();
    check(restored.position() == parked.position() && restored.yaw == parked.yaw &&
              restored.keyid == parked.keyid && !restored.rider,
          "unattended horse keeps its position, heading and identity");
    walker.move(w.continent(), -away * 3.F);
    order(w, SocialAction::Ride);
    check(w.campaign()->horses.front().rider == 1 &&
              glm::distance(walker.position(), parked.position()) < .01F,
          "return to the same horse to mount");
}

void campaign_horse_wall()
{
    Expedition game;
    std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid)->x = -30;
    game.data.session.campaign->horses = {{1, 1, 0, -28.4F, 0, 64, 90}};
    Save::write(game.slot.directory(), game.data);
    std::vector<ContinentBlock> wall{{{-29.3F, 0, 31}, {-29.1F, 3, 33}}};
    GameWorld w{Save{game.slot.directory()}, dialog_catalog, fixtures, wall};
    w.update(.05F, {});
    check(w.player(PlayerId{1}).on_ground() &&
              glm::distance(w.player(PlayerId{1}).position(),
                            w.campaign()->horses.front().position()) < Horse::reach,
          "rider is otherwise in reach");
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider, "cannot mount through a wall");
}

void campaign_horse_collision()
{
    Expedition game;
    game.data.session.campaign->horses = {{1, 1, 0, 1.2F, 0, 64, 0}};
    auto w = game.start();
    for (int i = 0; i < 20; ++i)
        update_world(w, .1F, {.player_intent = {.move = {1, 0}}});
    auto &p = w.player(PlayerId{1});
    check(p.position().x > 0 && p.position().x < .6F,
          "unmounted horse blocks walking through its body");
}

void campaign_horse_melee()
{
    Expedition game;
    auto &p = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    p.main_hand = 1001;
    auto &sword = *std::ranges::find(game.data.weapons, 1001U, &SerializedWeapon::keyid);
    sword.attack = 15;
    sword.range = 1.8F;
    std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid)->x = 16;
    game.data.session.campaign->horses = {{1, 1, 0, 0, 0, 62.65F, 90}};
    auto w = game.start();
    update_world(w, .25F, {.player_intent = {.swing_weapon = true}});
    auto const &horse = w.campaign()->horses.front();
    check(horse.hp() == Horse::max_health - 15,
          "only one hit for several blade samples and overlapping hitboxes");
    auto before = horse.position();
    for (int i = 0; i < 4; ++i)
        w.update(.05F, {});
    check(horse.position().z < before.z - .3F && horse.ai.value().flee_seconds > 0,
          "an injured horse flees the attacker");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto const &loaded = w.campaign()->horses.front();
    auto parked = loaded.position();
    w.update(.1F, {});
    check(loaded.hp() == Horse::max_health - 15 && loaded.position().z < parked.z,
          "injury and flight survive a save");
    for (int i = 0; i < 50; ++i)
        w.update(.1F, {});
    check(loaded.speed.value() == 0, "horse settles after leaving danger");
}

namespace {
void prepare_mounted_target(Expedition &game, float damage)
{
    auto &shooter = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    shooter.main_hand = game::bow.keyid;
    shooter.bag = {{game::arrow.keyid, 5}};
    auto &bow = *std::ranges::find(game.data.weapons, game::bow.keyid, &SerializedWeapon::keyid);
    bow.attack = damage;
    auto &rider = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
    rider.z = 56;
    rider.body_yaw = 90;
    rider.main_hand = 0;
    rider.equipment.clear();
    game.data.session.campaign->horses = {{1, 100025, 100025, 0, 0, 56, 90}};
}

void shoot(GameWorld &world, float pitch)
{
    update_world(world, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
    update_world(world, .01F,
                 {.player_intent = {.release_attack = true, .point_direction = {0, pitch, -1}}});
    for (int i = 0; i < 8; ++i)
        world.update(.05F, {});
}
} // namespace

void campaign_horse_arrow()
{
    Expedition game;
    prepare_mounted_target(game, 16);
    auto w = game.start();
    auto &rider = w.character({100025});
    rider.set_controller(nullptr);
    auto hp = rider.health().current();
    shoot(w, -.05F);
    auto const &mount = w.campaign()->horses.front();
    check(mount.hp() < Horse::max_health && mount.hp() > 0 && mount.rider == 100025 &&
              rider.health().current() == hp,
          "low arrow hits horse and leaves rider mounted");
    check(std::ranges::any_of(w.dropped_items(),
                              [](auto &item) {
                                  auto &hit = item.impact.value();
                                  return hit && hit->horse.value() == 1 && !hit->attached;
                              }),
          "arrow belongs to horse even with an overlapping character ID");
    auto horse_hp = mount.hp();
    shoot(w, .055F);
    check(rider.health().current() < hp && mount.hp() == horse_hp, "high arrow strikes only rider");
}

void campaign_horse_fall()
{
    Expedition game;
    prepare_mounted_target(game, 160);
    auto w = game.start();
    auto &rider = w.character({100025});
    rider.set_controller(nullptr);
    auto hp = rider.health().current();
    shoot(w, -.05F);
    auto const &mount = w.campaign()->horses.front();
    check(mount.dead() && !mount.rider && rider.health().current() == hp &&
              rider.fall().remaining > 0 && rider.incapacitated() && !rider.detained(),
          "killing horse throws rider without passing damage to them");
    check(glm::distance(mount.position(), rider.position()) > .7F, "rider lands beside horse");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &fallen = w.character({100025});
    check(fallen.fall().remaining > 0 && !fallen.can_act() && !fallen.detained() &&
              !fallen.wounded() && w.campaign()->horses.front().dead(),
          "fall and death survive reload");
    for (int i = 0; i < 20; ++i)
        w.update(.1F, {});
    check(!fallen.incapacitated() && fallen.fall().remaining == 0 && !fallen.dead(),
          "rider can act after getting up");
}

void campaign_moving_fall()
{
    Expedition game;
    prepare_mounted_target(game, 160);
    auto w = game.start();
    auto &rider = w.character({100025});
    TestCharacterController run{CharacterIntent{.move = {0, 1}}};
    RestoreCharacterController restore{rider, rider.controller()};
    rider.set_controller(nullptr);
    update_world(w, 1.1F, {.player_intent = {.swing_weapon = true, .hold_attack = true}});
    update_world(w, .01F,
                 {.player_intent = {.release_attack = true, .point_direction = {0, -.06F, -1}}});
    rider.set_controller(&run);
    auto const &horse = w.campaign()->horses.front();
    for (int i = 0; i < 10 && !horse.dead(); ++i)
        w.update(.05F, {});
    check(horse.dead() && rider.fall().vz > 0 && horse.position().z > 56,
          "fall inherits the horse's last horizontal velocity");
    auto start = rider.position();
    w.update(.1F, {});
    check(rider.position().z > start.z && rider.incapacitated(),
          "thrown rider continues forward under inertia");
    for (int i = 0; i < 6; ++i)
        w.update(.1F, {});
    check(!rider.moving() && rider.incapacitated(), "input cannot move the rider before recovery");
    for (int i = 0; i < 14; ++i)
        w.update(.1F, {});
    check(rider.moving() && !rider.incapacitated(), "controls resume after the rider gets up");
}

void campaign_horse_replacement()
{
    Expedition game;
    auto &h = game.data.session.campaign->horses.emplace_back(Horse{5, 1, 0, 1, 0, 64, 0});
    h.health = Health{Horse::max_health};
    auto w = game.start();
    order(w, SocialAction::Ride);
    check(!w.campaign()->horses.front().rider, "a dead horse cannot be mounted");
    order(w, SocialAction::BuyHorse);
    auto next = w.campaign()->horse_for(1);
    check(next && !next->dead() && next->keyid != 5 && w.campaign()->horses.front().dead(),
          "purchase a new horse without resurrecting the old one");
}

void campaign_charge()
{
    Expedition game;
    auto &leader = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    leader.main_hand = 1001;
    auto &weapon = *std::ranges::find(game.data.weapons, 1001U, &SerializedWeapon::keyid);
    weapon.attack = 10;
    weapon.range = 1.7F;
    auto w = game.start();
    order(w, SocialAction::BuyHorse);
    order(w, SocialAction::Ride);
    auto &p = w.player(PlayerId{1});
    auto &enemy = w.character({100025});
    auto start = p.position();
    enemy.move(w.continent(), {p.position().x - enemy.position().x, 0, 0});
    auto hp = enemy.health().current();
    update_world(w, .26F, {.player_intent = {.move = {0, -1}, .swing_weapon = true}});
    check(p.position().z < start.z - .5F && hp - enemy.health().current() > 10,
          "moving rider strikes without stopping and gains impact damage");
}

void campaign_escape()
{
    Expedition game;
    game.data.session.campaign->wounded = {{1, 100024, 5}};
    auto w = game.start();
    order(w, SocialAction::Escape);
    check(w.campaign()->wounded.empty() && w.player(PlayerId{1}).bag().quantity_of(1) == 45 &&
              w.character({100024}).bag().quantity_of(1) >= 5,
          "escape transfers purse to captor");
}

void campaign_capture()
{
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{0, 62, 8};
    gang.faction = 2;
    auto &target = *std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid);
    target.z = 63;
    target.health_lost = target.level.max_health() - 11;
    target.main_hand = 0;
    auto &leader = *std::ranges::find(game.data.characters, 1U, &SerializedCharacter::keyid);
    leader.main_hand = 1001;
    auto &vendor = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    vendor.x = 2;
    vendor.bag = {{1, 15}};
    game.data.session.campaign->markets.front().vendor = 2;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto level = p.level().value();
    update_world(w, 0, {.player_intent = {.swing_weapon = true}});
    w.update(.3F, {});
    check(!w.campaign()->wounded.empty() && w.character({100025}).incapacitated() &&
              w.character({100025}).wounded() && !w.character({100025}).detained() &&
              p.level().value() > level,
          "hostile melee defeat wounds enemy and raises level");
    order(w, SocialAction::Capture);
    check(p.party()->has_captive({100025}), "wounded raider becomes a prisoner");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto &actor = w.player(PlayerId{1});
    auto before = actor.bag().quantity_of(1);
    order(w, SocialAction::Ransom);
    order(w, SocialAction::Ransom);
    check(!actor.party()->has_captive({100025}) && actor.bag().quantity_of(1) == before + 6 &&
              w.character({2}).bag().quantity_of(1) == 9,
          "ransom releases once and costs the broker six");
}

void delivery_quote_changes()
{
    for (bool restock : {true, false}) {
        Expedition game;
        auto const &market = game.data.session.campaign->markets.front();
        std::ranges::find(game.data.characters, market.vendor, &SerializedCharacter::keyid)->bag = {
            {game::moneta.keyid, market.delivery_fee()}};
        auto world = game.start();
        greet_vendor(world, market.vendor);
        auto &bag = world.character({market.vendor}).bag();
        if (restock) {
            check(world.player({1}).bag().add(game::grain, 1), "prepare a sack to sell");
            order(world, SocialAction::Sell, market.vendor, game::grain.keyid);
            check(bag.quantity_of(game::grain.keyid),
                  "the merchant buys grain during the conversation");
        }
        else
            check(bag.remove(game::moneta, 1), "the merchant can no longer afford the delivery");
        reply_and_advance(world, "delivery_ask");
        auto const frame = capture_world(world);
        auto const &line = frame.character({market.vendor}).speech;
        auto const &menu = frame.players.at(PlayerId{1}).dialog;
        check(line &&
                  std::ranges::any_of(line->details,
                                      [](auto const &detail) {
                                          auto const *quote = std::get_if<DialogDelivery>(&detail);
                                          return quote && !quote->fee;
                                      }) &&
                  menu && std::ranges::contains(menu->responses, "delivery_back") &&
                  world.campaign()->journal.value().empty(),
              "the merchant withdraws stale terms without recording a new job");
    }
}

void merchant_dialog_turns()
{
    Expedition game;
    auto const &market = game.data.session.campaign->markets.front();
    std::ranges::find(game.data.characters, market.vendor, &SerializedCharacter::keyid)->bag = {
        {game::moneta.keyid, market.delivery_fee()}};
    std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid)->raid_zone =
        RaidZone{20, 64, 5};
    game.data.session.campaign->camps = {{3, 0, 0, 0, 0}};
    auto world = game.start();
    constexpr PlayerId id{1};
    auto const &journal = world.campaign()->journal.value();
    greet_vendor(world, market.vendor);
    reply(world, "delivery_ask");
    world.update(0, {{id, {.interact = true}}});
    check(journal.empty(), "leaving during the question does not reveal the delivery terms");

    greet_vendor(world, market.vendor);
    reply_and_advance(world, "delivery_back");
    reply(world, "bounty_ask");
    auto const duration = world.dialogs().catalog().settings().line_seconds;
    world.update(duration / 2, {});
    auto const asking = capture_world(world);
    auto const &dialog = asking.players.at(id).dialog;
    auto const &question = asking.player(id).speech;
    check(dialog && dialog->responses.empty() && question && question->choice_id == "bounty_ask" &&
              !asking.character({market.vendor}).speech && journal.empty(),
          "the question has its own turn and neither offer has been heard yet");
    world.update(duration / 2, {});
    auto const offer = capture_world(world);
    auto const &answer = offer.character({market.vendor}).speech;
    check(answer && answer->bounty && !offer.player(id).speech && journal.size() == 1 &&
              journal.front().kind == QuestKind::Bounty &&
              journal.front().target == answer->bounty->camp,
          "the merchant automatically answers and records only the requested bounty");

    auto const *conversation = world.dialogs().find(world.player(id));
    check(conversation, "the merchant waits for a decision");
    auto const index = response_index(*conversation, "bounty_accept");
    world.update(0, {{id, {.response_index = index}}});
    check(world.campaign()->camps.front().contractor == world.player(id).id().value,
          "the explicit reply accepts the offer before the acknowledgment");
    world.update(0, {{id, {.response_index = index}}});
    auto const accepting = capture_world(world);
    check(accepting.player(id).speech &&
              accepting.player(id).speech->choice_id == "bounty_accept" &&
              accepting.players.at(id).dialog && accepting.players.at(id).dialog->responses.empty(),
          "repeated input does not interrupt the player's spoken acceptance");
    world.update(0, {{id, {.advance_dialog = true}}});
    auto const receipt = capture_world(world);
    auto const &confirmation = receipt.character({market.vendor}).speech;
    check(confirmation && confirmation->bounty &&
              confirmation->bounty->status == DialogBounty::Status::Accepted,
          "advancing the player's line reveals the original confirmation without reapplying it");
}

void bounty_dialog()
{
    using enum QuestStage;
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{20, 64, 5};
    std::erase(gang.members, 100028U);
    std::ranges::find(game.data.characters, 100028U, &SerializedCharacter::keyid)->party = 4;
    game.data.parties.push_back({4, 1, 100028, {}, {}});
    game.data.parties.back().raid_zone = RaidZone{45, 64, 5};
    game.data.session.campaign->camps = {{4, 0, 0, 0, 0}, {3, 0, 0, 0, 0}};
    game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    Save::write(game.slot.directory(), game.data);
    GameWorld world{Save{game.slot.directory()}, fixtures / "dialogs/southfield.yaml", fixtures};
    constexpr PlayerId id{1};
    auto const &actor = world.player(id);
    auto const coins = actor.bag().quantity_of(game::moneta.keyid);
    auto const grain = actor.bag().quantity_of(game::grain.keyid);
    auto offer = [&] {
        auto const snapshot = capture_world(world);
        auto const &speaker = snapshot.character({100025});
        check(speaker.speech && speaker.speech->bounty, "the merchant explains the selected camp");
        return *speaker.speech->bounty;
    };

    auto const &journal = world.campaign()->journal.value();
    world.update(0, {{id, {.interact = true}}});
    check(!std::ranges::contains(journal, QuestKind::Bounty, &Quest::kind),
          "greeting the merchant does not reveal any bounties");
    reply_and_advance(world, "bounty_ask");
    auto const first = offer();
    check(first.camp == 3 && first.x == 20 && first.z == 64 && first.reward > 0,
          "first quote is the nearer camp");
    auto const &lead = journal_entry(world, 1, QuestKind::Bounty, 3, {Heard});
    check(lead.issuer == 100025 && lead.reward == first.reward &&
              std::ranges::count(journal, QuestKind::Bounty, &Quest::kind) == 1,
          "the journal records only the quote the merchant has explained");
    reply(world, "bounty_next");
    check(offer().camp == 4, "the other camp has its own quote");
    journal_entry(world, 1, QuestKind::Bounty, 4, {Heard});
    reply(world, "bounty_previous");
    auto const previous = offer();
    check(previous.camp == first.camp && previous.reward == first.reward,
          "browsing back restores the original quote");
    journal_entry(world, 1, QuestKind::Bounty, 3, {Heard});
    world.character({100026}).take_damage(world.character({100026}).health().maximum());
    reply_and_advance(world, "bounty_accept");
    check(offer().status == DialogBounty::Status::Unavailable &&
              std::ranges::none_of(world.campaign()->camps, &Outpost::contractor),
          "changed defenders invalidate the quote without silently taking another contract");
    reply_and_advance(world, "bounty_back");
    reply_and_advance(world, "bounty_ask");
    auto const chosen = offer();
    reply_and_advance(world, "bounty_accept");
    check(chosen.camp == 4 && offer().status == DialogBounty::Status::Accepted &&
              world.campaign()->camps.front().contractor == actor.id().value &&
              world.campaign()->camps.front().reward == chosen.reward &&
              !world.campaign()->camps.back().contractor,
          "only the selected camp is accepted at the quoted price");
    check(actor.bag().quantity_of(game::moneta.keyid) == coins &&
              actor.bag().quantity_of(game::grain.keyid) == grain &&
              world.players().at(id).service->result == ServiceResult::None,
          "bounty replies cannot trigger the stall's buy or sell choices");
    reply_and_advance(world, "bounty_back");
    reply(world, "BuyGrain");
    auto const stall = capture_world(world);
    auto const &menu = stall.players.at(id).dialog;
    auto const &merchant = stall.character({100025}).speech;
    check(actor.bag().quantity_of(game::grain.keyid) == grain + 1 && menu &&
              std::ranges::contains(menu->responses, "BuyGrain") && merchant && merchant->instant,
          "returning from a bounty leaves repeat purchases immediately available");
}

void journal_bounty()
{
    using enum QuestStage;
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{0, 64, 5};
    // The two merchants must both survive the defeat of the outpost party.
    std::erase(gang.members, 100025U);
    std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid)->party = 4;
    game.data.parties.push_back({4, 1, 100025, {}, {}});
    auto &other = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    other.x = 2;
    other.bag = {{game::grain.keyid, 1}};
    auto &state = *game.data.session.campaign;
    state.markets.insert(state.markets.begin(), Holding{other.keyid, 0, 0, 0, 0});
    state.camps = {{3, 0, 0, 0, 0}};
    state.wounded = {{100026, 0, .5}};
    auto w = game.start();
    auto const before = w.player({1}).bag().quantity_of(game::moneta.keyid);
    talk_to_vendor(w, other.keyid, 0, {"bounty_ask", "bounty_back"});
    check(!w.campaign()->camps.front().contractor,
          "browsing a merchant's offer and backing out never accepts it");
    auto const quoted = journal_entry(w, 1, QuestKind::Bounty, 3, {Heard}).reward;
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto const &lead = journal_entry(w, 1, QuestKind::Bounty, 3, {Heard});
    check(lead.issuer == other.keyid && lead.reward == quoted &&
              !w.campaign()->camps.front().contractor,
          "an unaccepted quote keeps its source and reward across a reload");
    w.update(.1F, {});
    talk_to_vendor(w, 100025, 0, {"bounty_ask", "bounty_back"});
    auto const &later = journal_entry(w, 1, QuestKind::Bounty, 3, {Heard});
    check(later.issuer == 100025 && later.reward == quoted &&
              later.notes.back().hour == w.local_hour(),
          "the source and date of a new quote change together even at the same price");
    auto &defender = w.character({100027});
    defender.take_damage(defender.health().maximum());
    talk_to_vendor(w, 100025, 0, {"bounty_ask", "bounty_accept"});
    auto const reward = w.campaign()->camps.front().reward;
    check(reward != quoted, "the second merchant quotes the changed garrison");
    talk_to_vendor(w, other.keyid);
    talk_to_vendor(w, 100025);
    auto const &offer = journal_entry(w, 1, QuestKind::Bounty, 3, {Accepted});
    check(!offer.closed() && offer.issuer == 100025 && offer.reward == reward && reward > 0 &&
              w.player({1}).bag().quantity_of(game::moneta.keyid) == before,
          "a duplicate commission cannot change the issuer and early conversation does not pay");

    for (auto *person : w.characters())
        if (person->party()->keyid() == 3 && !person->wounded())
            person->take_damage(person->health().maximum());
    w.update(.01F, {});
    w.update(.5F, {});
    journal_entry(w, 1, QuestKind::Bounty, 3, {Accepted, Cleared, Raided});
    auto &recovered = w.character({100026});
    recovered.take_damage(recovered.health().maximum());
    w.update(.01F, {});
    order(w, SocialAction::Claim, 3);
    auto check_no_collection = [&](unsigned vendor) {
        greet_vendor(w, vendor);
        auto choices = [&] { return capture_world(w).players.at(PlayerId{1}).dialog->responses; };
        if (std::ranges::contains(choices(), "bounty_ask"))
            reply_and_advance(w, "bounty_ask");
        check(!std::ranges::contains(choices(), "bounty_collect"),
              "only the original issuer can offer payment and only until the reward is claimed");
        w.update(0, {{PlayerId{1}, {.interact = true}}});
    };
    check_no_collection(other.keyid);
    check(w.campaign()->camps.front().contractor == 1 &&
              w.player({1}).bag().quantity_of(game::moneta.keyid) == before &&
              w.campaign()->reports.empty(),
          "another merchant cannot settle the contract even with the issuer in reach");
    talk_to_vendor(w, 100025);
    talk_to_vendor(w, 100025, 0, {"bounty_ask", "bounty_back"});
    check(w.campaign()->camps.front().reward == reward && w.campaign()->reports.empty(),
          "closing the conversation or backing out of a payable bounty keeps it open");

    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    auto const &active =
        journal_entry(w, 1, QuestKind::Bounty, 3, {Accepted, Cleared, Raided, Cleared, Secured});
    check(active.issuer == 100025 && !active.closed(), "the unpaid contract retains its issuer");
    greet_vendor(w, 100025);
    reply_and_advance(w, "bounty_ask");
    auto const snapshot = capture_world(w);
    auto const &speech = snapshot.character({100025}).speech;
    check(speech && speech->bounty && speech->bounty->camp == 3 && speech->bounty->reward == reward,
          "the original issuer identifies the completed camp and agreed reward before payment");
    auto &bag = w.player({1}).bag();
    auto original = bag;
    bag = game::Bag{game::moneta.weight};
    check(bag.add(game::moneta, 1), "fill the bag after viewing the reward");
    reply_and_advance(w, "bounty_collect");
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    check(bag.quantity_of(game::moneta.keyid) == 1 &&
              w.campaign()->camps.front().reward == reward && w.campaign()->reports.empty() &&
              !journal_entry(w, 1, QuestKind::Bounty, 3,
                             {Accepted, Cleared, Raided, Cleared, Secured})
                   .closed(),
          "a full bag leaves the reward and journal open for the next conversation");
    bag = std::move(original);
    talk_to_vendor(w, 100025, reward, {"bounty_ask", "bounty_collect"});
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    check_no_collection(100025);
    auto const &paid = journal_entry(w, 1, QuestKind::Bounty, 3,
                                     {Accepted, Cleared, Raided, Cleared, Secured, Paid});
    check(paid.closed() && paid.reward == reward && paid.issuer == 100025 &&
              w.player({1}).bag().quantity_of(game::moneta.keyid) == before + reward &&
              w.campaign()->reports.size() == 1 && w.campaign()->reports.front().witness == 100025,
          "collecting from the original issuer pays once and credits that merchant");
}

void journal_legacy()
{
    Expedition game;
    auto &state = *game.data.session.campaign;
    std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid)->raid_zone =
        RaidZone{0, 64, 5};
    state.camps = {{3, 0, 1, 19, 0}};
    state.markets.insert(state.markets.begin(), Holding{2, 0, 0, 0, 0});
    auto world = game.start();
    auto const &entry = journal_entry(world, 1, QuestKind::Bounty, 3, {QuestStage::Accepted});
    check(entry.issuer == 100025 && entry.reward == 19,
          "a contract without notes keeps its price and is assigned to the nearer merchant");
    auto saved = world.snapshot();
    std::ranges::find(saved.characters, 2U, &SerializedCharacter::keyid)->x = 1;
    Save::write(game.slot.directory(), saved);
    world.load(Save{game.slot.directory()});
    check(journal_entry(world, 1, QuestKind::Bounty, 3, {QuestStage::Accepted}).issuer == 100025,
          "a closer merchant on reload does not replace the assigned issuer");
}

void journal_delivery()
{
    using enum QuestStage;
    Expedition game;
    game.data.session.players = {{1, 1}, {9, 2}};
    std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid)->x = 1;
    std::ranges::find(game.data.characters, 100025U, &SerializedCharacter::keyid)->bag.clear();
    auto w = game.start();
    auto &second = w.player({9});
    greet_vendor(w, 100025);
    auto const poor = capture_world(w);
    auto const &choices = poor.players.at(PlayerId{1}).dialog;
    check(choices && !std::ranges::contains(choices->responses, "delivery_ask") &&
              w.campaign()->journal.value().empty(),
          "a merchant without funds cannot offer payment");
    auto const &market = poor.players.at(PlayerId{1}).campaign->markets.front();
    check(market.accessible && !market.delivery,
          "the unfunded stall can trade but offers no delivery on the campaign panel");
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    auto const fee = w.campaign()->markets.front().delivery_fee();
    check(w.character({100025}).bag().add(game::moneta, 2 * fee), "fund two deliveries");
    w.update(.01F, {});
    check(w.campaign()->journal.value().empty(),
          "standing next to an empty stall does not reveal a delivery");
    greet_vendor(w, 100025);
    auto const greeting = capture_world(w);
    check(greeting.players.at(PlayerId{1}).campaign->markets.front().delivery == fee,
          "a funded stall offers the same payment on the panel and in dialogue");
    auto const matches = [&](auto const &detail) {
        auto const *offer = std::get_if<DialogDelivery>(&detail);
        return offer && offer->fee == fee && offer->quantity == Holding::delivery_quantity;
    };
    auto const &opening = greeting.character({100025}).speech;
    check(opening && opening->shortage && std::ranges::none_of(opening->details, matches) &&
              w.campaign()->journal.value().empty(),
          "the merchant mentions the shortage without disclosing the offer");
    reply_and_advance(w, "delivery_ask");
    auto const terms = capture_world(w);
    auto const &speech = terms.character({100025}).speech;
    check(speech && std::ranges::any_of(speech->details, matches),
          "the merchant tells the listener the quantity and payment");
    check(w.campaign()->journal.value().size() == 1 &&
              journal_entry(w, 1, QuestKind::Delivery, 100025, {Shortage}).reward == fee,
          "only the listener records the offer");
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    second.set_body_direction(w.character({100025}).position() - second.position());
    w.update(0, {{PlayerId{9}, {.interact = true}}});
    reply_and_advance(w, "delivery_ask", {9});
    journal_entry(w, 2, QuestKind::Delivery, 100025, {Shortage});
    reply_and_advance(w, "delivery_bye", {9});
    check(!w.dialogs().find(second), "the spoken farewell ends the delivery conversation");
    order(w, SocialAction::Deliver);
    check(!journal_entry(w, 1, QuestKind::Delivery, 100025, {Shortage}).closed(),
          "a refused delivery leaves the shortage open");

    second.move(w.continent(), {6, 0, 0});
    check(w.player({1}).bag().add(game::grain, Holding::delivery_quantity), "load the grain");
    order(w, SocialAction::Deliver);
    order(w, SocialAction::Deliver);
    auto const &receipt = journal_entry(w, 1, QuestKind::Delivery, 100025, {Shortage, Delivered});
    check(receipt.closed() && receipt.reward == w.campaign()->markets.front().delivery_fee(),
          "only the character who delivered the grain records the payment");
    check(!journal_entry(w, 2, QuestKind::Delivery, 100025, {Shortage}).closed(),
          "the absent character has not seen the new stock");
    second.move(w.continent(), {-6, 0, 0});
    w.update(.01F, {});
    check(journal_entry(w, 2, QuestKind::Delivery, 100025, {Shortage, Restocked}).closed(),
          "returning to the refilled stall closes the other character's lead");

    check(w.character({100025}).bag().remove(game::grain, Holding::delivery_quantity),
          "the stall runs out again");
    w.update(.01F, {});
    journal_entry(w, 1, QuestKind::Delivery, 100025, {Shortage, Delivered});
    talk_to_vendor(w, 100025, 0, {"delivery_ask"});
    unsigned receipts = 0, open = 0;
    for (auto const &entry : w.campaign()->journal.value()) {
        if (entry.actor != 1 || entry.kind != QuestKind::Delivery || entry.target != 100025)
            continue;
        if (entry.closed() && entry.notes.back().stage == Delivered)
            ++receipts;
        if (!entry.closed() && entry.notes.back().stage == Shortage)
            ++open;
    }
    check(receipts == 1 && open == 1,
          "a later shortage opens a separate lead and preserves the previous receipt");
}

void journal_rumor()
{
    using enum QuestStage;
    Expedition game;
    auto &data = game.data;
    data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    data.session.southfield->quotes.value().push_back({100026, 0, 7, 8});
    auto &source = *std::ranges::find(data.characters, 100026U, &SerializedCharacter::keyid);
    source.x = 0;
    source.z = 62;
    std::ranges::find(data.characters, 100025U, &SerializedCharacter::keyid)->x = 12;
    Save::write(game.slot.directory(), data);
    GameWorld w{Save{game.slot.directory()}, fixtures / "dialogs/bulletin.yaml", fixtures};
    check(w.campaign()->journal.value().empty(), "an NPC's knowledge is private until shared");
    greet_vendor(w, source.keyid);
    journal_entry(w, 1, QuestKind::Delivery, 100025, {Heard});
    reply(w, "work");
    w.update(.02F, {});
    journal_entry(w, 1, QuestKind::Delivery, 100025, {Heard});
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    auto &actor = w.player({1});
    actor.move(w.continent(), {12, 0, 0});
    w.update(0, {});
    journal_entry(w, 1, QuestKind::Delivery, 100025, {Heard, Restocked});
    actor.move(w.continent(), {-12, 0, 0});
    greet_vendor(w, source.keyid);
    journal_entry(w, 1, QuestKind::Delivery, 100025, {Heard, Restocked});
}

void journal_farm()
{
    using enum QuestStage;
    Expedition game;
    game.data.session.southfield = Southfield{100025, 100026, 100027, 100028, 9};
    std::ranges::find(game.data.characters, 100026U, &SerializedCharacter::keyid)->x = 2;
    Save::write(game.slot.directory(), game.data);
    GameWorld w{Save{game.slot.directory()}, fixtures / "dialogs/bulletin.yaml", fixtures};
    greet_vendor(w, 100026);
    reply(w, "land");
    check(w.campaign()->journal.value().empty(),
          "asking a question does not reveal the answer before it is spoken");
    w.update(.02F, {});
    check(!w.campaign()->markets.front().owner &&
              journal_entry(w, 1, QuestKind::Farm, 100025, {Heard}).notes.front().hour ==
                  w.local_hour(),
          "hearing about a deed records a dated lead without buying land");
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    w.set_local_hour(10);
    order(w, SocialAction::PurchaseLand);
    order(w, SocialAction::PurchaseLand);
    check(!journal_entry(w, 1, QuestKind::Farm, 100025, {Purchased}).closed(),
          "buying the first field opens a journal entry");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    w.set_local_hour(12);
    order(w, SocialAction::ExpandFarm);
    check(w.player({1}).bag().add(game::wood, Holding::wood_per_field), "supply another expansion");
    order(w, SocialAction::ExpandFarm);
    auto const &farm = journal_entry(w, 1, QuestKind::Farm, 100025, {Purchased, Expanded});
    check(farm.closed() && farm.notes.front().hour == 10 && farm.notes.back().hour == 12,
          "the first expansion completes the original dated notes across a reload");
}

void campaign_outpost()
{
    Expedition game;
    auto &gang = *std::ranges::find(game.data.parties, 3U, &SerializedParty::keyid);
    gang.raid_zone = RaidZone{0, 64, 5};
    auto &vendor = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    vendor.x = 2;
    auto &state = *game.data.session.campaign;
    state.markets.front().vendor = 2;
    state.camps = {{3, 0, 0, 0, 0}};
    auto w = game.start();
    talk_to_vendor(w, vendor.keyid, 0, {"bounty_ask", "bounty_accept"});
    auto reward = w.campaign()->camps[0].reward;
    check(reward > 0, "local broker posts a bounty");
    order(w, SocialAction::Claim, 3);
    check(!w.campaign()->camps[0].ruler, "cannot claim defended camp");
    for (auto *a : w.characters())
        if (a->party()->keyid() == 3)
            a->take_damage(a->health().maximum());
    order(w, SocialAction::Claim, 3);
    greet_vendor(w, vendor.keyid);
    reply_and_advance(w, "bounty_ask");
    // Leave the four-metre trading radius while staying inside the five-metre conversation.
    auto &actor = w.player({1});
    actor.move(w.continent(), {-2.5F, 0, 0});
    reply_and_advance(w, "bounty_collect");
    check(actor.bag().quantity_of(game::moneta.keyid) == 50 &&
              w.campaign()->camps.front().reward == reward,
          "leaving trading range before confirming prevents payment");
    w.update(0, {{PlayerId{1}, {.interact = true}}});
    actor.move(w.continent(), {2.5F, 0, 0});
    talk_to_vendor(w, vendor.keyid, reward, {"bounty_ask", "bounty_collect"});
    talk_to_vendor(w, vendor.keyid);
    check(w.campaign()->camps[0].ruler == 1 &&
              w.player(PlayerId{1}).bag().quantity_of(1) == 50 + reward,
          "leader receives contract once after claiming camp");
    for (int i = 0; i < 241; ++i)
        w.update(.1F, {});
    check(w.player(PlayerId{1}).bag().quantity_of(1) == 53 + reward,
          "defended camp pays its garrison");
    auto count = w.characters().size();
    for (auto *a : w.characters())
        if (a->party()->keyid() == 1)
            a->move(w.continent(), {12, 0, 0});
    for (int i = 0; i < 241; ++i)
        w.update(.1F, {});
    check(w.characters().size() == count + 1 && !w.campaign()->camps[0].ruler,
          "abandoned camp attracts new raiders");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    check(w.characters().size() == count + 1, "new raider survives reload");
}

void wound_and_detention()
{
    Expedition game;
    // This fixture advances one campaign hour per second. Each character recovers
    // from one restriction while the other is still active.
    game.data.session.campaign->wounded = {{1, 0, .25F}, {2, 0, 1.F}};
    game.data.session.relations.value().crimes = {{.offender = 1, .faction = 2, .sentence = 1.F},
                                                  {.offender = 2, .faction = 2, .sentence = .25F}};
    auto world = game.start();
    auto const &player = world.character({1});
    auto const &member = world.character({2});
    check(player.wounded() && player.detained() && member.wounded() && member.detained(),
          "load restores both restrictions");
    world.update(.5F, {});
    check(!player.wounded() && player.detained() && !player.can_act(),
          "recovering from a wound does not end detention");
    check(member.wounded() && !member.detained() && !member.can_act(),
          "serving a sentence does not heal a wound");
    world.update(.5F, {});
    check(player.can_act() && member.can_act(), "both restrictions have expired");
}

void campaign_supply()
{
    Expedition game;
    auto &member = *std::ranges::find(game.data.characters, 2U, &SerializedCharacter::keyid);
    member.x = 2;
    member.health_lost = 70.F;
    game.data.session.campaign->wounded = {{2, 0, 3}};
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &m = w.character({2});
    check(m.wounded() && !m.can_act() && !m.detained(),
          "a restored wound blocks action independently of detention");
    check(p.bag().add(game::meal, 1) && p.bag().add(game::sword, 1), "carry supplies");
    order(w, SocialAction::Tend, 2);
    order(w, SocialAction::Supply, 2, 1001);
    check(!m.incapacitated() && m.health().lost() == 30 && m.bag().quantity_of(1001) == 1 &&
              !p.bag().quantity_of(1001),
          "meal treats member and sword changes hands");
}

void campaign_news()
{
    Expedition game;
    auto &state = *game.data.session.campaign;
    state.markets.push_back({100026, 0, 0, 0, 0});
    state.reports = {{100025, 1, 3, 2, 9}};
    auto &trader = *std::ranges::find(game.data.characters, 100024U, &SerializedCharacter::keyid);
    trader.x = 0;
    trader.z = 61;
    trader.patrol = true;
    trader.journey = Journey{
        0, 0, .5F, {{0, 0, 61, 1, false, 100025, false}, {9, 0, 61, 1, false, 100026, true}}};
    auto &buyer = *std::ranges::find(game.data.characters, 100026U, &SerializedCharacter::keyid);
    buyer.x = 9;
    buyer.z = 62;
    auto w = game.start();
    w.update(.1F, {});
    check(!std::ranges::contains(w.campaign()->reports, 100026U, &Report::witness),
          "no news before arrival");
    for (int i = 0; i < 140; ++i)
        w.update(.1F, {});
    auto &reports = w.campaign()->reports;
    auto report = std::ranges::find(reports, 100026U, &Report::witness);
    check(report != reports.end() && report->camp == 3 && report->trust == 1,
          "caravan carries news without multiplying trust");
}

void campaign_delivery()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    check(v.bag().remove(game::grain, 3) && p.bag().add(game::grain, 2), "prepare shortage");
    order(w, SocialAction::Deliver);
    check(p.bag().quantity_of(10) == 2 && v.bag().quantity_of(1) == 15,
          "short delivery stays with player");
    check(p.bag().add(game::grain, 1), "complete load");
    order(w, SocialAction::Deliver);
    order(w, SocialAction::Deliver);
    check(v.bag().quantity_of(10) == 3 && p.bag().quantity_of(1) == 57 &&
              w.campaign()->reports.front().trust == 3,
          "delivery ends shortage and rewards once");
}

void campaign_capacity()
{
    Expedition game;
    auto w = game.start();
    auto &p = w.player(PlayerId{1});
    auto &v = w.character({100025});
    p.bag() = game::Bag{100};
    check(p.bag().add(game::moneta, 10), "fill bag");
    order(w, SocialAction::Buy, 100025, 1001);
    check(p.bag().quantity_of(1) == 10 && v.bag().quantity_of(1) == 15 &&
              v.bag().quantity_of(1001) == 1,
          "failed purchase leaves goods and money untouched");
}

void campaign_route()
{
    GameWorld w{Save{"runtime/server/saves/01"}, "runtime/server/dialogs/catalog.yaml",
                "runtime/server"};

    auto &buyer = w.character({330});
    auto &trader = w.character({517});
    auto initial = buyer.bag().quantity_of(game::grain.keyid);
    bool loaded = false;
    for (int i = 0; i < 2400 && buyer.bag().quantity_of(game::grain.keyid) <= initial; ++i) {
        w.update(.1F, {});
        loaded |= trader.bag().quantity_of(game::grain.keyid) > 0;
    }
    check(loaded && buyer.bag().quantity_of(game::grain.keyid) > initial &&
              glm::distance(trader.position(), buyer.position()) <= 4,
          "grain reaches Longwind by caravan");
}
} // namespace tests
