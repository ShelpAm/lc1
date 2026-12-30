#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <map>
#include <print>
#include <set>
#include <spdlog/spdlog.h>
#include <vector>

using namespace lc1;

namespace {
// Both borrows live until the benchmark's GameWorld is destroyed. No reloads.
struct Convoy {
    Character *trader;
    PatrolAiCharacterController *controller;
    unsigned home;
    unsigned due = 0;
    bool outbound = false;
    std::map<unsigned, unsigned> inventory{};
    std::set<unsigned> imports{};
};

void arrive(Convoy &convoy, GameWorld &world)
{
    auto &controller = *convoy.controller;
    auto const path = controller.path();
    std::size_t target = 0;
    if (convoy.outbound && path.size() > 2) {
        auto const dest =
            std::ranges::find_if(path.subspan(1), [](auto const &p) { return p.market; });
        target = static_cast<std::size_t>(dest - path.begin());
    }
    auto &actor = *convoy.trader;
    auto const offset = path[target].position - actor.position();
    // An event run skips travel and contacts between markets. GameWorld handles the visit.
    actor.advance_march(world.continent(), {offset.x, offset.z},
                        std::max(1.F, glm::length(offset) / actor.walk_speed()));
    for (auto id : actor.party()->members()) {
        auto &person = world.character(id);
        if (person.companion_order() != CompanionOrder::Follow || !person.can_act())
            continue;
        auto const delta = path[target].position - person.position();
        person.advance_march(world.continent(), {delta.x + 3, delta.z},
                             std::max(1.F, glm::length(delta) / person.walk_speed()));
    }
    controller.resume_at(target, 0);
}

void schedule(Convoy &convoy, unsigned hour, double seconds_per_hour)
{
    auto const path = convoy.controller->path();
    if (path.size() <= 2) {
        convoy.due = hour + 1;
        convoy.outbound = false;
        return;
    }
    double seconds = path.front().wait_seconds;
    for (std::size_t i = 1; i < path.size(); ++i) {
        seconds +=
            glm::distance(path[i - 1].position, path[i].position) / convoy.trader->walk_speed();
        if (path[i].market)
            break;
    }
    convoy.due = hour + static_cast<unsigned>(std::ceil(seconds / seconds_per_hour));
    convoy.outbound = convoy.controller->target() == 0;
}
} // namespace

int main(int argc, char **argv)
{
    unsigned days = 0;
    bool const events = argc == 3 && std::string_view(argv[2]) == "--events";
    if (argc == 2 || events) {
        std::string_view arg = argv[1];
        auto const end = arg.data() + arg.size();
        auto const parsed = std::from_chars(arg.data(), end, days);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return EXIT_FAILURE;
    }
    if (!days) {
        std::println(stderr, "lc1_economy_benchmark DAYS [--events]");
        return EXIT_FAILURE;
    }
    spdlog::set_level(spdlog::level::warn);
    auto const settings = SimulationSettings::load("runtime/server");
    Save const save{"runtime/server/saves/01"};
    GameWorld world{save, "runtime/server/dialogs/catalog.yaml", "runtime/server", {}, settings};
    auto const start = world.local_hour();
    std::vector<Convoy> fleet;
    for (auto const &[id, npc] : save.characters()) {
        auto const &route = npc.journey.value();
        if (!route || !route->caravan.value())
            continue;
        auto &actor = world.character({id});
        auto &convoy = fleet.emplace_back(
            &actor, dynamic_cast<PatrolAiCharacterController *>(actor.controller()),
            route->stops.front().market);
        for (auto const &bid : route->caravan.value()->bids) {
            convoy.inventory[bid.item] = actor.bag().quantity_of(bid.item);
            if (bid.buyer == convoy.home)
                convoy.imports.insert(bid.item);
        }
    }
    // Track the same wallets even if a resident joins another party.
    std::set<CharacterId> wallets;
    for (auto const &market : world.campaign()->markets) {
        auto const &economy = market.economy.value();
        if (!economy)
            continue;
        wallets.insert(CharacterId{market.vendor});
        auto const &members = world.parties().at(economy->residents).members();
        wallets.insert(members.begin(), members.end());
    }
    for (auto const &convoy : fleet)
        wallets.insert(convoy.trader->id());
    auto balance = [&] {
        std::uint64_t total = 0;
        for (auto id : wallets)
            total += world.character(id).bag().quantity_of(game::moneta.keyid);
        return total;
    };
    std::println("balance 0 {}", balance());
    auto const ticks = events ? 24U
                              : static_cast<unsigned>(24 * settings.world.seconds_per_hour *
                                                      settings.world.tick_rate);
    std::println("mode={} caravans={}", events ? "events" : "world", fleet.size());
    using Clock = std::chrono::steady_clock;
    Clock::duration elapsed{};
    for (unsigned day = 0; day < days; ++day) {
        auto const begin = Clock::now();
        for (unsigned tick = 0; tick < ticks; ++tick) {
            auto const hour = day * 24 + tick;
            if (events) {
                world.set_local_hour(start + hour);
                for (auto &convoy : fleet)
                    if (convoy.due == hour)
                        arrive(convoy, world);
            }
            world.update(events ? .1F : 1.F / settings.world.tick_rate, {});
            for (auto &convoy : fleet) {
                if (events && convoy.due == hour)
                    schedule(convoy, hour, settings.world.seconds_per_hour);
                auto const &actor = *convoy.trader;
                for (auto &[key, before] : convoy.inventory) {
                    unsigned const after = actor.bag().quantity_of(key);
                    if (after < before && actor.can_act()) {
                        for (auto const &point : convoy.controller->path()) {
                            if (!point.market ||
                                glm::distance(actor.position(),
                                              world.character({point.market}).position()) > 4)
                                continue;
                            std::println("sale {} {} {} {} {} {}", day + 1, actor.id().value,
                                         point.market,
                                         point.market != convoy.home
                                             ? "out"
                                             : (convoy.imports.contains(key) ? "return" : "resale"),
                                         key, before - after);
                            break;
                        }
                    }
                    before = after;
                }
            }
        }
        elapsed += Clock::now() - begin;
        for (auto const &market : world.campaign()->markets) {
            if (!market.economy.value())
                continue;
            auto const &b = world.character({market.vendor}).bag();
            std::println("market {} {} {} {} {} {} {} {} {} {} {} {}", day + 1, market.vendor,
                         b.quantity_of(1), b.quantity_of(10), b.quantity_of(11), b.quantity_of(2),
                         b.quantity_of(3), b.quantity_of(15), b.quantity_of(16), b.quantity_of(17),
                         b.quantity_of(1007), b.quantity_of(1010));
        }
        for (auto const &convoy : fleet) {
            auto const &actor = *convoy.trader;
            auto const pos = actor.position();
            std::println("trader {} {} {} {} {:.0f} {:.0f} {}", day + 1, actor.id().value,
                         actor.bag().quantity_of(1), convoy.controller->path().size(), pos.x, pos.z,
                         actor.can_act());
        }
        std::println("balance {} {}", day + 1, balance());
        std::fflush(stdout);
    }
    std::println("days={} ticks_per_day={} day_mean_ms={:.3f}", days, ticks,
                 std::chrono::duration<double, std::milli>(elapsed).count() / days);
}
