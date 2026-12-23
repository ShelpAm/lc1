#include "character-input.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
#include <spdlog/spdlog.h>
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
    auto settings = SimulationSettings::load("runtime/server");
    float dt = 1.F / settings.world.tick_rate;
    Save save{"runtime/server/saves/01"};
    std::cout << "base " << save.characters().size() << " dt " << 1000 * dt << std::endl;
    std::mt19937 gen(11);
    std::vector<glm::vec3> positions;
    std::uniform_real_distribution<float> x(-15000, 15000), z(-13000, 7000);
    bool const large = argc == 2 && std::string_view{argv[1]} == "--large";
    auto const sizes = large ? std::vector<std::size_t>{10000, 100000}
                             : std::vector<std::size_t>{save.characters().size(), 1200, 2000, 4000};
    for (unsigned moving : {0U, 10U, 100U})
        for (std::size_t count : sizes) {
            if (moving == 10 && !large)
                continue;
            auto const start = Clock::now();
            if (count < save.characters().size() || (moving && count == save.characters().size()))
                continue;
            std::vector<std::unique_ptr<TestCharacterController>> ctrl;
            GameWorld w{
                save, "runtime/server/dialogs/catalog.yaml", "runtime/server", {}, settings};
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
            auto prev = capture_world(w);
            std::vector<double> step, snap, total, interp;
            int const warmup = large ? 30 : 10;
            int const samples = large ? 90 : 40;
            for (int i = 0; i < warmup + samples; ++i) {
                auto a = Clock::now();
                w.set_local_hour(9. + i * dt / settings.world.seconds_per_hour);
                w.update(dt, {});
                auto b = Clock::now();
                auto cur = capture_world(w, 1, &prev);
                auto c = Clock::now();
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
            std::cout << count << " "
                      << (moving == 100 ? "walk"
                          : moving      ? "mixed"
                                        : "idle")
                      << " world=" << pct(step) << " snapshot=" << pct(snap)
                      << " p50=" << pct(total) << " p95=" << pct(total, .95)
                      << " p99=" << pct(total, .99) << " detailed=" << prev.characters.size()
                      << " interp=" << pct(interp) << " moving="
                      << std::ranges::count_if(w.characters(), [](auto *a) { return a->moving(); })
                      << std::endl;
        }
}
