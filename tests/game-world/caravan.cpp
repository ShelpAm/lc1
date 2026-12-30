#include "game-world/fixture.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace tests {
using namespace lc1;

namespace {
constexpr unsigned trader = 100024, source = 100025, buyer = 100026, smith = 100027;

struct Freight {
    TestSaveSlot slot;
    SerializedWorld data = Save{slot.directory()}.data();

    SerializedCharacter &actor(unsigned id)
    {
        return *std::ranges::find(data.characters, id, &SerializedCharacter::keyid);
    }

    Freight()
    {
        data.session.example = 0;
        data.session.campaign = Campaign{
            .hour = 9,
            .markets = {{source, 0, 0, 0, 0, 2}, {buyer, 0, 0, 0, 0, 5}, {smith, 0, 0, 0, 0, 4}},
            .camps = {},
            .reports = {},
            .wounded = {},
            .horses = {}};
        // Goods go from inside the city gate to either the village or its smithy.
        auto &leader = actor(trader);
        leader.x = 0;
        leader.z = -1;
        leader.patrol = true;
        leader.main_hand = 0;
        leader.bag = {{1, 30}};
        leader.journey =
            Journey{0,
                    0,
                    .5F,
                    {{0, 0, -1, 2, false, source, false}, {0, 0, 0, 0, false, 0, false}},
                    Caravan{4, {{buyer, 10, 1, 4}, {smith, 10, 1, 3}}}};
        actor(source).x = 2;
        actor(source).z = -2;
        actor(source).bag = {{10, 8}};
        actor(buyer).x = 2;
        actor(buyer).z = 112;
        actor(buyer).bag = {{1, 60}, {10, 3}};
        actor(smith).x = -12;
        actor(smith).z = 110;
        actor(smith).bag = {{1, 60}, {10, 3}};
        actor(1).x = 20;
    }

    void employ(Industry industry, unsigned plots, unsigned residents = 1)
    {
        actor(trader).patrol = false;
        actor(trader).journey.value().reset();
        data.session.campaign->markets.front().economy = LocalEconomy{industry, plots, residents};
    }

    GameWorld start(SimulationSettings settings = {})
    {
        Save::write(slot.directory(), data);
        return GameWorld{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    }

    void danger()
    {
        actor(2).x = -2;
        actor(2).z = -2;
        actor(2).recruitment = Recruitment{ServiceType::Mercenary, 1, 1, 0};
        auto &raider = actor(100028);
        raider.party = 4;
        raider.x = 20;
        raider.z = 42;
        std::erase(std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->members,
                   raider.keyid);
        data.parties.push_back({.keyid = 4,
                                .faction = 2,
                                .leader = raider.keyid,
                                .members = {},
                                .captives = {},
                                .raid_zone = RaidZone{0, 42, 8}});
        data.session.campaign->camps.push_back({4, 0, 0, 0, 0});
    }
};

unsigned count(GameWorld const &world, unsigned id, unsigned item)
{
    return world.character({id}).bag().quantity_of(item);
}

bool visits(GameWorld const &world, unsigned id)
{
    auto const *patrol =
        dynamic_cast<PatrolAiCharacterController const *>(world.character({trader}).controller());
    return patrol && std::ranges::contains(patrol->path(), id, &Waypoint::market);
}
} // namespace

void caravan_choice()
{
    Freight game;
    auto &markets = game.data.session.campaign->markets;
    markets.front().materials.value().push_back({11, 2, 3, 2});
    markets.back().materials.value().push_back({11, 2, 8, 7});
    game.actor(source).bag.push_back({11, 6});
    game.actor(trader).journey.value()->caravan.value()->bids.push_back({smith, 11, 2, 7});
    auto w = game.start();
    w.update(.1F, {});
    check(visits(w, smith) && !visits(w, buyer) && count(w, trader, 11) == 6 &&
              count(w, trader, 10) == 0 && count(w, trader, 1) == 21 && count(w, source, 1) == 9,
          "higher total margin selects another buyer and three complete two-meal lots");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    for (int tick = 0; tick < 2000 && !count(w, smith, 11); ++tick)
        w.update(.1F, {});
    check(count(w, smith, 11) == 6 && count(w, smith, 1) == 39 && count(w, trader, 1) == 42 &&
              count(w, trader, 11) == 0 && count(w, source, 1) == 9 &&
              glm::distance(w.character({trader}).position(), w.character({smith}).position()) <= 4,
          "after reload the merchant walks to the buyer and settles once from real inventory");
}

void caravan_limits()
{
    for (bool weight : {true, false}) {
        Freight game;
        game.actor(trader).bag = {{1, 7}};
        if (weight)
            game.actor(trader).bag_capacity = 1030;
        auto w = game.start();
        w.update(.1F, {});
        auto const lots = weight ? 2U : 3U;
        check(count(w, trader, 10) == lots && count(w, trader, 1) == 7 - 2 * lots &&
                  count(w, source, 10) == 8 - lots && count(w, source, 1) == 2 * lots,
              "cash and post-payment carrying capacity bound the shipment");
    }
}

void caravan_requote()
{
    Freight game;
    game.data.session.campaign->markets[1].grain_base = 2;
    auto w = game.start();
    w.update(.1F, {});
    check(visits(w, buyer) && count(w, trader, 10) == 4,
          "a distant price change is unknown at dispatch");
    for (int tick = 0; tick < 2600 && !visits(w, smith); ++tick)
        w.update(.1F, {});
    check(visits(w, smith) && count(w, buyer, 10) == 3 && count(w, trader, 10) == 4 &&
              count(w, source, 10) == 4 && count(w, trader, 1) == 22,
          "a bad bid is corrected in person and the unsold cargo goes to another buyer");
}

void caravan_partial_sale()
{
    Freight game;
    game.actor(buyer).bag = {{1, 9}, {10, 3}};
    auto w = game.start();
    w.update(.1F, {});
    for (int tick = 0; tick < 4000 && count(w, smith, 10) == 3; ++tick)
        w.update(.1F, {});
    check(count(w, buyer, 10) == 5 && count(w, buyer, 1) == 1 && count(w, smith, 10) == 5 &&
              count(w, smith, 1) == 54 && count(w, trader, 1) == 36 && count(w, trader, 10) == 0 &&
              count(w, source, 10) == 4,
          "the first buyer pays for two lots and the second receives just the two unsold lots");
}

void caravan_wait()
{
    Freight game;
    game.data.session.campaign->markets.front().grain_base = 3;
    game.actor(source).bag = {{10, 1}};
    SimulationSettings settings;
    settings.world.seconds_per_hour = 20;
    auto w = game.start(settings);
    for (int i = 0; i < 250; ++i)
        w.update(.1F, {});
    check(!visits(w, buyer) && !visits(w, smith) && count(w, trader, 1) == 30 &&
              count(w, source, 10) == 1 &&
              glm::distance(w.character({trader}).position(), w.character({source}).position()) < 4,
          "the scarcity premium leaves no profitable order and the merchant stays home");
    check(w.character({source}).bag().add(game::grain, 7), "restock the source");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    w.update(.1F, {});
    check(count(w, trader, 10) == 0, "reloading a waiting merchant does not trigger a purchase");
    for (int i = 0; i < 200 && !visits(w, buyer); ++i)
        w.update(.1F, {});
    check(visits(w, buyer) && count(w, trader, 10) == 4 && count(w, trader, 1) == 18 &&
              count(w, source, 10) == 4,
          "the next market check picks up the lower price after restocking");
}

void caravan_hiring()
{
    for (unsigned fee : {1U, 8U}) {
        Freight game;
        game.danger();
        game.actor(2).recruitment.value().signing_bonus = fee;
        auto w = game.start();
        w.update(.1F, {});
        auto const &guard = w.character({2});
        auto const &leader = w.character({trader});
        bool const hired = fee == 1;
        check(bool(leader.party()->contract({2})) == hired &&
                  (guard.companion_order() == CompanionOrder::Follow) == hired &&
                  count(w, trader, 1) == (hired ? 21U : 22U),
              "only an escort whose protection covers signing and wages is hired");
        Save::write(game.slot.directory(), w.snapshot());
        w.load(Save{game.slot.directory()});
        w.update(.1F, {});
        check(bool(w.character({trader}).party()->contract({2})) == hired &&
                  count(w, trader, 1) == (hired ? 21U : 22U),
              "reloading a hired convoy never repeats payment or recruitment");
    }
}

void caravan_risk()
{
    Freight game;
    game.danger();
    game.actor(2).recruitment.value().signing_bonus = 8;
    game.actor(trader).journey.value()->caravan.value()->bids = {{buyer, 10, 1, 3}};
    auto w = game.start();
    w.update(.1F, {});
    check(count(w, trader, 10) == 0, "a dangerous break-even trip is declined");
    game.data.session.campaign->camps.front().ruler = 3;
    auto safe = game.start();
    safe.update(.1F, {});
    check(count(safe, trader, 10) == 4 && !safe.character({trader}).party()->contract({2}),
          "securing the same crossing makes the trade profitable without a hire");
}

void caravan_backhaul()
{
    Freight game;
    auto &markets = game.data.session.campaign->markets;
    markets[0].materials.value().push_back({17, 1, 6, 5});
    markets[1].materials.value().push_back({17, 1, 2, 1});
    game.actor(trader).journey.value()->caravan.value()->bids.push_back({source, 17, 1, 5});
    game.actor(source).bag.push_back({1, 30});
    game.actor(buyer).bag = {{1, 9}, {10, 3}, {17, 2}};
    auto w = game.start();
    for (int tick = 0; tick < 2000 && !count(w, trader, 17); ++tick)
        w.update(.1F, {});
    check(count(w, buyer, 10) == 6 && count(w, buyer, 1) == 1 && !count(w, buyer, 17) &&
              count(w, trader, 17) == 2 && count(w, trader, 10) == 1,
          "return purchases fund a third grain lot and leave room for the unsold grain");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    for (int tick = 0; tick < 2000 && !count(w, source, 17); ++tick)
        w.update(.1F, {});
    check(count(w, source, 17) == 2 && count(w, source, 1) == 28 && count(w, trader, 1) == 40 &&
              count(w, trader, 10) == 1 && !count(w, trader, 17) && visits(w, smith),
          "both shipments survive reload, settle separately and preserve every coin");
}

void caravan_recovery()
{
    Freight game;
    game.actor(trader).journey.value()->caravan.value()->bids = {
        {buyer, 10, 1, 4, BidObservation{0, 9}}};
    SimulationSettings settings;
    settings.world.seconds_per_hour = 20;
    auto w = game.start(settings);
    w.update(.1F, {});
    check(!visits(w, buyer) && count(w, trader, 10) == 0,
          "a recent refusal prevents speculative dispatch");
    w.set_local_hour(9 + 24 * 5);
    for (int i = 0; i < 700 && !visits(w, buyer); ++i)
        w.update(.1F, {});
    check(visits(w, buyer) && count(w, trader, 10) > 0,
          "old news cannot permanently close the only route");
}

void caravan_reserves()
{
    for (bool limited_space : {false, true}) {
        Freight game;
        game.data.session.campaign->markets[1].economy = LocalEconomy{Industry::Town, 1, 3};
        // The merchant could buy a sack, but that would spend the next wage
        // or occupy the space needed by the single plot.
        auto &stall = game.actor(buyer);
        stall.bag = {{1, limited_space ? 20U : 7U}};
        if (limited_space)
            stall.bag_capacity = 1000;
        auto w = game.start();
        w.update(.1F, {});
        check(visits(w, buyer), "the initial buyer is selected before its constraints are known");
        for (int tick = 0; tick < 2600 && !visits(w, smith); ++tick)
            w.update(.1F, {});
        check(visits(w, smith) && count(w, trader, 10) == 4 && !count(w, buyer, 10) &&
                  count(w, buyer, 1) == (limited_space ? 20U : 7U),
              "the market retains space for harvest and cash for work");
    }
}

void local_industries()
{
    for (auto industry : {Industry::Pasture, Industry::Mine, Industry::Forest, Industry::Mill}) {
        Freight game;
        game.employ(industry, 3);
        game.actor(source).bag = {{1, 100}};
        auto w = game.start();
        w.set_local_hour(24);
        w.update(0, {});
        if (industry == Industry::Pasture)
            check(count(w, source, 15) && count(w, source, 16),
                  "pastures raise livestock and shear wool");
        if (industry == Industry::Mine)
            check(count(w, source, 3), "mines deliver pig iron");
        if (industry == Industry::Forest)
            check(count(w, source, 2), "forest work delivers timber");
        if (industry == Industry::Mill)
            check(count(w, source, 11) && count(w, source, 10) < 3,
                  "mills process the harvest into meals");
    }
}

void settlement_production()
{
    Freight game;
    game.employ(Industry::Farm, 3, 1);
    game.actor(source).bag = {{1, 100}};
    game.actor(2).bag.clear();
    auto w = game.start();
    w.set_local_hour(24);
    w.update(0, {});
    check(count(w, source, 10) == 2 && !count(w, 2, 10) && count(w, 2, 1) > 0 &&
              count(w, source, 1) + count(w, 2, 1) == 100,
          "three plots yield three sacks, one consumed by a paid resident");
    Save::write(game.slot.directory(), w.snapshot());
    w.load(Save{game.slot.directory()});
    w.set_local_hour(24);
    w.update(0, {});
    check(count(w, source, 10) == 2, "reload cannot replay a harvest");
    w.set_local_hour(72);
    w.update(0, {});
    auto gradual = game.start();
    for (double hour : {48., 72.}) {
        gradual.set_local_hour(hour);
        gradual.update(0, {});
    }
    check(count(w, source, 10) > 2 && count(w, source, 10) == count(gradual, source, 10) &&
              count(w, source, 1) == count(gradual, source, 1),
          "calendar catch-up includes each day's work and expenses once");
    game.actor(2).x = 200;
    auto absent = game.start();
    absent.set_local_hour(24);
    absent.update(0, {});
    check(!count(absent, source, 10) && count(absent, source, 1) == 100,
          "absent workers draw no wages and cannot harvest");
}

void household_order()
{
    Freight game;
    game.employ(Industry::Farm, 2, 3);
    game.actor(source).bag.clear();
    game.actor(buyer).x = 4;
    game.actor(buyer).z = -1;
    game.actor(buyer).bag = {{1, 8}};
    auto &worker = game.actor(100028);
    worker.bag.clear();
    auto w = game.start();
    w.set_local_hour(24);
    w.update(0, {});
    check(count(w, source, 10) == 1 && count(w, 100028, 1) > 0 &&
              count(w, 100028, 1) + count(w, buyer, 1) == 8 && count(w, source, 1) == 0,
          "a household funds one harvest and takes the first sack without creating cash");
    w.set_local_hour(48);
    w.update(0, {});
    check(count(w, source, 1) > 0 && !count(w, source, 10) &&
              count(w, source, 1) + count(w, 100028, 1) + count(w, buyer, 1) == 8,
          "a second household purchase restores working capital to the empty shop");
}

void caravan_credit()
{
    Freight game;
    game.actor(source).bag = {{10, 8}, {1, 3}};
    game.actor(trader).bag = {{1, 30}, {17, 1}};
    auto &leader = game.actor(trader);
    auto &caravan = *leader.journey.value()->caravan.value();
    caravan.bids.push_back({source, 17, 1, 5});
    caravan.backhaul = Shipment{17, 1, 2, 1};
    game.data.session.campaign->markets.front().materials.value().push_back({17, 1, 6, 5});
    auto w = game.start();
    w.update(.1F, {});
    check(count(w, source, 17) == 1 && count(w, trader, 17) == 0 &&
              count(w, source, 1) + count(w, trader, 1) == 33 && count(w, trader, 10) > 0 &&
              count(w, trader, 10) + count(w, source, 10) == 8 && visits(w, buyer),
          "a new export pays for the unsold return order without stranding the caravan");
}

void town_workshops()
{
    Freight game;
    game.employ(Industry::Town, 1, 1);
    game.actor(source).bag = {{1, 100}, {2, 1}, {3, 1}, {16, 1}};
    auto w = game.start();
    w.set_local_hour(24);
    w.update(0, {});
    check(count(w, source, 17) == 1 && count(w, source, 1007) == 1 && !count(w, source, 2) &&
              !count(w, source, 3) && !count(w, source, 16),
          "weaving and smithing consume the actual wool, timber and pig iron");
    w.set_local_hour(48);
    w.update(0, {});
    check(count(w, source, 1007) == 1 && !count(w, source, 1010) && count(w, source, 17) == 1,
          "no second batch without raw materials");
}

void settlement_prices()
{
    Freight game;
    game.actor(1).x = 0;
    game.actor(1).z = -2;
    game.actor(1).bag = {{1, 100}};
    game.actor(source).bag = {{1, 40}, {17, 1}};
    game.data.session.campaign->markets.front().economy = LocalEconomy{Industry::Town, 1, 1};
    auto w = game.start();
    auto quote = [&] {
        auto const view = capture_world(w);
        auto const &items = view.players.at({1}).campaign->markets.front().items;
        auto const cloth = std::ranges::find(items, 17, &MarketView::Item::id);
        check(cloth != items.end(), "the nearby trading panel lists local textile prices");
        return cloth->price;
    };
    auto scarce = quote();
    check(w.character({source}).bag().add(game::cloth, 9), "deliver cloth");
    auto bulk = quote();
    check(bulk.buy < scarce.buy && bulk.sell < scarce.sell,
          "surplus lowers both sides of the quote");
    w.update(.1F, {{PlayerId{1}, {.social = SocialRequest{SocialAction::Buy, source, 17}}}});
    check(count(w, 1, 1) == 100 - bulk.buy && count(w, 1, 17) == 1,
          "the player gets the exact displayed price");
}
} // namespace tests
