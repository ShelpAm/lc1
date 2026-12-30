#include "character-input.hpp"
#include "lc1/game/character/patrol-ai-character-controller.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/session/game-server.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/client.hpp"
#include "support/save-slot.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
#include <spdlog/spdlog.h>
#include <string>
#include <thread>
using namespace lc1;
using Clock = std::chrono::steady_clock;

double ms(Clock::time_point a, Clock::time_point b)
{
    return std::chrono::duration<double, std::milli>(b - a).count();
}

double pct(std::vector<double> v, double p = .5)
{
    std::ranges::sort(v);
    return v[std::size_t((v.size() - 1) * p)];
}

class WalkingController final : public TestCharacterController {
  public:
    WalkingController() : TestCharacterController(CharacterIntent{.move = {1, 0}}) {}

    bool allows_coarse_update() const override { return true; }
};

int main(int argc, char **argv)
{
    spdlog::set_level(spdlog::level::err);
    if (argc >= 2 && std::string_view{argv[1]} == "--battle") {
        if (argc > 3)
            return EXIT_FAILURE;
        tests::TestSaveSlot slot;
        for (unsigned files : {25U, 125U, 250U}) {
            // Allow the regression runner to retry just one formation size.
            if (argc == 3 && std::to_string(files * 8) != argv[2])
                continue;
            auto data = Save{tests::fixtures / "saves/01"}.data();
            data.session.players.clear();
            data.session.example = 0;
            data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
            auto soldier = data.characters.front();
            data.characters.clear();
            soldier.patrol = false;
            soldier.equipment.clear();
            soldier.main_hand = 1001;
            soldier.courage = 1;
            soldier.combat_behavior = CombatBehavior::Aggressive;
            soldier.companion_order = CompanionOrder::None;
            for (auto &party : data.parties) {
                bool const north = party.keyid == 1;
                party.faction = north ? 1 : 2;
                party.members.clear();
                for (unsigned i = 0; i < files * 4; ++i) {
                    soldier.keyid = 1 + data.characters.size();
                    soldier.party = party.keyid;
                    soldier.x = (float(i % files) - files * .5F) * 1.35F;
                    // The widest ranks cross the stall on the road at z=30.
                    soldier.z = 320 + (north ? -1.F : 1.F) * (.7F + 1.4F * (i / files));
                    soldier.y = 0;
                    soldier.body_yaw = north ? 180 : 0;
                    if (!i)
                        party.leader = soldier.keyid;
                    else
                        party.members.push_back(soldier.keyid);
                    data.characters.push_back(soldier);
                }
            }
            Save::write(slot.directory(), data);
            GameWorld world{Save{slot.directory()}, tests::dialog_catalog, tests::fixtures};
            std::vector<double> steps;
            for (int tick = 0; tick < 100; ++tick) {
                auto start = Clock::now();
                world.update(.05F, {});
                steps.push_back(ms(start, Clock::now()));
            }
            unsigned hits = 0, attacks = 0;
            for (auto *actor : world.characters()) {
                hits += actor->hit_sequence();
                attacks += actor->melee().sequence();
            }
            std::cout << "battle=" << data.characters.size() << " p50_ms=" << pct(steps)
                      << " p95_ms=" << pct(steps, .95) << " attacks=" << attacks << " hits=" << hits
                      << std::endl;
            if (!hits)
                return EXIT_FAILURE;
            if (argc == 3)
                return EXIT_SUCCESS;
        }
        return argc == 2 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    auto settings = SimulationSettings::load("runtime/server");
    float dt = 1.F / settings.world.tick_rate;
    bool const preview = argc == 2 && std::string_view{argv[1]} == "--preview";
    bool const threaded = argc == 2 && std::string_view{argv[1]} == "--threaded";
    bool const network = argc == 2 && std::string_view{argv[1]} == "--network";
    Save save{preview || threaded ? "runtime/server/saves/100k" : "runtime/server/saves/01"};
    std::cout << "base " << save.characters().size() << " dt " << 1000 * dt << std::endl;
    if (threaded || network) {
        using namespace std::chrono_literals;
        GameServer server{save.directory(), "runtime/server/dialogs/catalog.yaml", "runtime/server",
                          settings};
        auto &simulation = server.simulation();
        auto const initial = simulation.snapshot();
        if ((threaded && initial->character_count() != 100000) || !initial->players.empty())
            return EXIT_FAILURE;
        GameClient connection{server.endpoint(), "runtime/server",
                              "runtime/server/dialogs/catalog.yaml"};
        auto const player = connection.player_id();
        tests::select_character(connection, {1});
        auto const sequence = connection.send({});
        // Exclude startup and any snapshots queued while the client loaded the map.
        auto const deadline = Clock::now() + 60s;
        while (connection.presentation_snapshot().players.at(player).input_sequence != sequence) {
            if (Clock::now() > deadline)
                return EXIT_FAILURE;
            std::this_thread::sleep_for(1ms);
        }
        auto const first_tick = connection.presentation_snapshot().tick;
        auto const baseline_bytes = connection.received_bytes();
        auto const start = Clock::now();
        unsigned frames = 0;
        auto tick = first_tick;
        while (tick < first_tick + 150) {
            auto const frame = connection.presentation_snapshot();
            if (frame.character_count() != initial->character_count() || Clock::now() - start > 60s)
                return EXIT_FAILURE;
            ++frames;
            tick = frame.tick;
            if (tick >= first_tick + 150)
                break;
            std::this_thread::sleep_until(start +
                                          std::chrono::microseconds{frames * 1000000LL / 60});
        }
        auto const elapsed = ms(start, Clock::now());
        auto const bytes = connection.received_bytes() - baseline_bytes;
        auto const frame = connection.presentation_snapshot();
        auto const &ack = frame.players.at(player);
        auto const host = simulation.snapshot();
        if (ack.input_sequence != sequence || !ack.input_tick ||
            ack.input_tick != host->players.at(player).input_tick)
            return EXIT_FAILURE;
        auto const saving = Clock::now();
        auto saved = simulation.save_data().get();
        auto const save_ms = ms(saving, Clock::now());
        if (saved.characters.size() != initial->character_count())
            return EXIT_FAILURE;
        for (std::size_t i = 0; i < saved.characters.size(); ++i)
            if (saved.characters[i].keyid != initial->character_at(i).keyid)
                return EXIT_FAILURE;
        std::cout << "threaded ticks=" << tick - first_tick << " elapsed_ms=" << elapsed
                  << " snapshot_kB_s=" << bytes / elapsed << " frames=" << frames
                  << " input_tick=" << ack.input_tick << " saved_ids=" << saved.characters.size()
                  << " save_request_ms=" << save_ms << std::endl;
        return EXIT_SUCCESS;
    }
    std::mt19937 gen(11);
    std::vector<glm::vec3> positions;
    std::uniform_real_distribution<float> x(-15000, 15000), z(-13000, 7000);
    bool const mixed = argc == 2 && std::string_view{argv[1]} == "--mixed";
    bool const large = mixed || (argc == 2 && std::string_view{argv[1]} == "--large");
    auto const sizes = preview || mixed ? std::vector<std::size_t>{100000}
                       : large
                           ? std::vector<std::size_t>{10000, 100000}
                           : std::vector<std::size_t>{save.characters().size(), 1200, 2000, 4000};
    for (unsigned moving : {0U, 10U, 100U})
        for (std::size_t count : sizes) {
            if ((preview && moving) || (mixed && moving != 10) || (moving == 10 && !large))
                continue;
            auto const start = Clock::now();
            if (count < save.characters().size() || (moving && count == save.characters().size()))
                continue;
            std::vector<std::unique_ptr<TestCharacterController>> ctrl;
            GameWorld w{
                save, "runtime/server/dialogs/catalog.yaml", "runtime/server", {}, settings};
            if (preview && w.characters().size() != count) {
                std::cerr << "Preview requires the generated 100k slot from "
                             "tools/run-population-demo.sh\n";
                return EXIT_FAILURE;
            }
            WorldCollision col{w.continent(), w.trees(), w.ore_nodes(), &w.terrain()};
            std::uint32_t extra = 0;
            while (w.characters().size() < count) {
                if (extra == positions.size()) {
                    glm::vec2 p{x(gen), z(gen)};
                    auto y = w.continent().ground_height(p);
                    if (!y || glm::length(p) < 1000)
                        continue;
                    glm::vec3 at{p.x, *y, p.y};
                    if (!col.can_stand(at, .3, 1.8))
                        continue;
                    positions.push_back(at);
                }
                auto &a = w.spawn_npc(4, {.keyid = 500000 + extra, .name = "test"},
                                      {.position = positions[extra]});
                if (extra % 100 < moving) {
                    ctrl.push_back(std::make_unique<WalkingController>());
                    a.set_controller(ctrl.back().get());
                }
                ++extra;
            }
            std::cout << count << " setup_ms=" << ms(start, Clock::now()) << std::endl;
            auto const setup = Clock::now();
            auto prev = w.initial_snapshot();
            if (preview)
                std::cout << "initial_snapshot_ms=" << ms(setup, Clock::now()) << std::endl;
            WorldSnapshot retired;
            std::vector<double> step, snap, total, interp, publishing;
            std::size_t peak_columns = 0, first_scheduled = 0;
            std::vector<double> dirty_pages;
            int const warmup = preview ? 0 : large ? 30 : 10;
            int const samples = preview ? 250 : large ? 90 : 40;
            for (int i = 0; i < warmup + samples; ++i) {
                auto a = Clock::now();
                w.set_local_hour(9. +
                                 (i + (preview ? 1 : 0)) * dt / settings.world.seconds_per_hour);
                w.update(dt, {});
                auto b = Clock::now();
                auto cur = capture_world(w, 1, &prev);
                auto c = Clock::now();
                if (preview) {
                    retired = std::move(prev);
                    prev = std::move(cur);
                    auto const published = Clock::now();
                    publishing.push_back(ms(c, published));
                    total.push_back(ms(a, published));
                    step.push_back(ms(a, b));
                    snap.push_back(ms(b, c));
                    auto frame = interpolate_world(retired, prev, .5F);
                    if (frame.character_count() != count)
                        return EXIT_FAILURE;
                    interp.push_back(ms(published, Clock::now()));
                    if (i == 0)
                        first_scheduled = w.scheduled_count();
                    peak_columns = std::max(peak_columns, w.marching_columns());
                    if (retired.remote && prev.remote && prev.remote->ids == retired.remote->ids) {
                        std::size_t changed = 0;
                        for (std::size_t j = 0; j < prev.remote->pages.size(); ++j)
                            changed += prev.remote->pages[j] != retired.remote->pages[j];
                        dirty_pages.push_back(static_cast<double>(changed));
                    }
                    continue;
                }
                {
                    auto draw = interpolate_world(prev, cur, .5F);
                    if (draw.character_count() != count)
                        return EXIT_FAILURE;
                }
                auto d = Clock::now();
                if (i >= warmup) {
                    step.push_back(ms(a, b));
                    snap.push_back(ms(b, c));
                    total.push_back(ms(a, c));
                    interp.push_back(ms(c, d));
                }
                prev = std::move(cur);
            }
            if (preview) {
                unsigned traders = 0, loaded = 0;
                for (auto const *c : w.characters()) {
                    auto const *route =
                        dynamic_cast<PatrolAiCharacterController const *>(c->controller());
                    if (route && std::ranges::any_of(route->path(), [](auto const &stop) {
                            return stop.market != 0;
                        })) {
                        ++traders;
                        loaded += c->bag().quantity_of(game::grain.keyid) > 0;
                    }
                }
                std::cout << "preview first_scheduled=" << first_scheduled
                          << " scheduled=" << w.scheduled_count() << " detailed_bytes="
                          << prev.characters.size() * sizeof(CharacterSnapshot)
                          << " pages=" << (prev.remote ? prev.remote->pages.size() : 0)
                          << " changed_pages_p50=" << (dirty_pages.empty() ? 0 : pct(dirty_pages))
                          << " peak_columns=" << peak_columns << " traders=" << traders
                          << " carrying_grain=" << loaded << " retirement_ms=" << pct(publishing)
                          << " peak_tick=" << (std::ranges::max_element(total) - total.begin() + 1)
                          << " peak_ms=" << std::ranges::max(total)
                          << " first_world_ms=" << step.front()
                          << " first_snapshot_ms=" << snap.front() << " over_budget="
                          << std::ranges::count_if(total, [&](double v) { return v > 1000. * dt; })
                          << "/" << samples << " ";
            }
            std::cout << count << " "
                      << (preview         ? "preview"
                          : moving == 100 ? "walk"
                          : moving        ? "mixed"
                                          : "idle")
                      << " world=" << pct(step) << " snapshot=" << pct(snap)
                      << " p50=" << pct(total) << " p95=" << pct(total, .95)
                      << " p99=" << pct(total, .99) << " detailed=" << prev.characters.size()
                      << " interp=" << pct(interp) << " moving="
                      << std::ranges::count_if(w.characters(), [](auto *a) { return a->moving(); })
                      << std::endl;
        }
}
