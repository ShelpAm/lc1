// Default mode times source-free SWE. --compare runs the full hydrology update.
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/terrain/hydrology.hpp"
#include "lc1/game/terrain/swe.hpp"
#include "support/check.hpp"
#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using tests::check;
using Clock = std::chrono::steady_clock;

using lc1::swe::Cell;

struct Patch {
    int width, height;
    double dx, g;
    std::vector<double> bed;
    std::vector<Cell> cells;

    Patch(int w, int h, double spacing, double gravity)
        : width(w), height(h), dx(spacing), g(gravity), bed(w * h), cells(w * h)
    {
    }

    double volume() const
    {
        double sum = 0;
        for (auto const &cell : cells)
            sum += cell.h;
        return sum * dx * dx;
    }
};

struct Timing {
    int steps{};
    double ms{};
};

Timing advance(Patch &p, double duration, int workers)
{
    auto const initial = p.volume();
    auto const w = p.width;
    std::vector<Cell> next(p.cells.size());
    std::vector<double> maxima(workers);
    for (auto &a : p.cells)
        a.c = std::sqrt(p.g * a.h);
    double dt = 0;
    double remaining = duration;
    int steps = 0;
    Clock::time_point start, finish;
    // Each worker writes only its strip. The barrier reduces the Courant
    // bound for the next step and swaps buffers once all rows are complete.
    std::barrier sync(workers, [&]() noexcept {
        if (steps == 0)
            start = Clock::now();
        else
            p.cells.swap(next);
        double const speed = *std::ranges::max_element(maxima);
        dt = speed > 0 ? std::min(remaining, .4 * p.dx / speed) : remaining;
        if (dt == 0)
            finish = Clock::now();
        else {
            remaining -= dt;
            ++steps;
        }
    });
    auto run = [&](int id) {
        int const begin = w * (p.height * id / workers);
        int const end = w * (p.height * (id + 1) / workers);
        auto speed = [](Cell a) { return std::max(std::abs(a.u), std::abs(a.v)) + a.c; };
        for (int i = begin; i < end; ++i)
            maxima[id] = std::max(maxima[id], speed(p.cells[i]));
        sync.arrive_and_wait();
        while (dt > 0) {
            double fastest = 0;
            double const ratio = dt / p.dx;
            for (int i = begin; i < end; ++i) {
                auto const a = p.cells[i];
                auto side = [&](int j, double x, double z, bool boundary) {
                    if (!boundary)
                        return face(a, p.cells[j], p.bed[i] - p.bed[j], p.g, x, z);
                    Cell wall = a;
                    if (x != 0)
                        wall.u = -wall.u;
                    else
                        wall.v = -wall.v;
                    return face(a, wall, 0, p.g, x, z);
                };
                auto const l = side(i - 1, -1, 0, i % w == 0);
                auto const r = side(i + 1, 1, 0, i % w == w - 1);
                auto const b = side(i - w, 0, -1, i < w);
                auto const t = side(i + w, 0, 1, i >= w * (p.height - 1));
                double const h = a.h - ratio * (l.mass + r.mass + b.mass + t.mass);
                double const qx = a.h * a.u - ratio * (l.x + r.x + b.x + t.x);
                double const qz = a.h * a.v - ratio * (l.z + r.z + b.z + t.z);
                // Retain the mass of thin films without dividing by a vanishing depth.
                double const inv = h > 1e-5 ? 1. / h : 0.;
                next[i] = {h, qx * inv, qz * inv, std::sqrt(p.g * h)};
                fastest = std::max(fastest, speed(next[i]));
            }
            maxima[id] = fastest;
            sync.arrive_and_wait();
        }
    };
    std::vector<std::jthread> threads;
    for (int i = 1; i < workers; ++i)
        threads.emplace_back(run, i);
    run(0);
    threads.clear();
    for (auto const &c : p.cells)
        check(c.h >= 0 && std::isfinite(c.h) && std::isfinite(c.u) && std::isfinite(c.v),
              "nonphysical shallow-water state");
    check(std::abs(p.volume() - initial) <= 1e-9 * std::max(1., initial), "water volume changed");
    return {steps, std::chrono::duration<double, std::milli>(finish - start).count()};
}

void verify()
{
    Patch lake(80, 40, .25, 9.8);
    for (int i = 0; i < lake.width * lake.height; ++i) {
        lake.bed[i] = .125 * ((i % lake.width) / 4 + i / lake.width / 8);
        lake.cells[i].h = std::max(0., 2. - lake.bed[i]);
    }
    auto reference = lake.cells;
    advance(lake, 1, 4);
    for (std::size_t i = 0; i < reference.size(); ++i)
        check(lake.cells[i].h == reference[i].h && lake.cells[i].u == 0 && lake.cells[i].v == 0,
              "a stationary shoreline moved");
    for (double h : {1., 4.}) {
        Patch dam(6400, 4, .00625, 9.8);
        for (int i = 0; i < dam.width * dam.height; ++i)
            if (i % dam.width < dam.width / 2)
                dam.cells[i].h = h;
        advance(dam, 1, 1);
        // Ritter's dry-bed solution at t=1: h(x)=(2 sqrt(g H)-x)^2/(9g).
        double const expected = 2 * std::sqrt(dam.g * h) - 3 * std::sqrt(dam.g * .01 * h);
        int x = dam.width - 1;
        while (x > 0 && dam.cells[x].h < .01 * h)
            --x;
        double const actual = (x + .5 - dam.width / 2) * dam.dx;
        std::cout << std::format("dam H={} m, 1% depth at 1s: {:.3f} m (analytic {:.3f})\n", h,
                                 actual, expected);
        check(std::abs(actual - expected) < .05 * expected,
              "dam wave differs by more than 5% from Ritter solution");
    }
}

// Restrict the same fine patch by area averaging bed, depth and discharge.
// A coarse cell can mix a narrow river with its banks; measure that loss.
Patch restrict_patch(Patch const &fine, int factor)
{
    Patch coarse(fine.width / factor, fine.height / factor, fine.dx * factor, fine.g);
    for (int z = 0; z < fine.height; ++z)
        for (int x = 0; x < fine.width; ++x) {
            int const i = z * fine.width + x, j = z / factor * coarse.width + x / factor;
            auto &c = coarse.cells[j];
            auto const a = fine.cells[i];
            c.h += a.h;
            c.u += a.h * a.u;
            c.v += a.h * a.v;
            coarse.bed[j] += fine.bed[i];
        }
    for (std::size_t i = 0; i < coarse.cells.size(); ++i) {
        auto &c = coarse.cells[i];
        if (c.h > 0) {
            c.u /= c.h;
            c.v /= c.h;
        }
        c.h /= factor * factor;
        coarse.bed[i] /= factor * factor;
    }
    return coarse;
}
} // namespace

int main(int argc, char **argv)
{
    using namespace lc1;
    verify();
    auto const cfg = SimulationSettings::load("runtime/server");
    auto const land = Continent::make_present();
    Terrain terrain;
    if (argc == 2 && std::string_view(argv[1]) == "--regional") {
        Hydrology water;
        water.load(land, terrain, {}, cfg.hydrology, cfg.weather, cfg.world);
        auto const hz = cfg.world.tick_rate;
        std::vector<double> costs;
        auto previous = water.surface();
        auto const start = Clock::now();
        for (unsigned tick = 1; tick <= 600 * hz; ++tick) {
            auto const begin = Clock::now();
            water.update(land, terrain, 1.F / hz);
            if (previous == water.surface())
                continue;
            previous = water.surface();
            costs.push_back(
                std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
            if (tick % (60 * hz) == 0) {
                auto const &river = previous->regional;
                std::cout << std::format(
                    "t={} wet={} moving={} fine={}\n", tick / hz,
                    std::ranges::count_if(river, [](auto r) { return r.depth_mm >= 5; }),
                    std::ranges::count_if(river, [](auto r) { return r.x_cm_s || r.z_cm_s; }),
                    previous->columns.size());
            }
        }
        auto const time = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        check(!costs.empty(), "no water updates");
        std::ranges::sort(costs);
        std::cout << std::format("regional={} world_tick_mean_ms={:.3f} published={} "
                                 "median_ms={:.3f} p95_ms={:.3f} max_ms={:.3f}\n",
                                 previous->regional.size(), time / (600 * hz), costs.size(),
                                 costs[costs.size() / 2], costs[costs.size() * 95 / 100],
                                 costs.back());
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--compare") {
        for (bool mixed : {false, true}) {
            auto settings = cfg.hydrology;
            settings.mixed_swe = mixed;
            Hydrology simulation;
            simulation.load(land, terrain, {}, settings, cfg.weather, cfg.world);
            auto const hz = cfg.world.tick_rate;
            double total = 0, peak = 0;
            for (unsigned i = 1; i <= 50 * hz; ++i) {
                auto const begin = Clock::now();
                simulation.update(land, terrain, 1.F / hz);
                double const ms =
                    std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
                total += ms;
                peak = std::max(peak, ms);
                if (i % hz)
                    continue;
                auto const &columns = simulation.surface()->columns;
                // City South Road probe on the present map, X [-4,4], Z [20,36].
                double road = 0;
                for (auto const &c : columns)
                    if (std::abs(c.x * Terrain::spacing) <= 4 && c.z * Terrain::spacing >= 20 &&
                        c.z * Terrain::spacing <= 36)
                        road = std::max(road, c.depth);
                std::cout
                    << std::format(
                           "mixed={} t={} columns={} road={:.4f} m mean={:.2f} ms peak={:.2f} ms\n",
                           mixed, i / hz, columns.size(), road, total / hz, peak)
                    << std::flush;
                total = peak = 0;
            }
        }
        return 0;
    }
    Hydrology water;
    water.load(land, terrain, {}, cfg.hydrology, cfg.weather, cfg.world);
    // Capture after 50 world seconds. Batch the warm-up to avoid publishing every tick.
    water.update(land, terrain, 50);
    auto const surface = water.surface();
    check(!surface->columns.empty(), "benchmark needs surface water");
    int x0 = surface->columns.front().x, x1 = x0, z0 = surface->columns.front().z, z1 = z0;
    for (auto const &c : surface->columns) {
        x0 = std::min(x0, c.x);
        x1 = std::max(x1, c.x);
        z0 = std::min(z0, c.z);
        z1 = std::max(z1, c.z);
    }
    constexpr auto dx = Terrain::spacing;
    constexpr int pad = 128;
    x0 -= pad;
    z0 -= pad;
    Patch fine((x1 - x0 + pad + 16) / 16 * 16, (z1 - z0 + pad + 16) / 16 * 16, dx,
               cfg.physics.gravity);
    for (int z = 0; z < fine.height; ++z)
        for (int x = 0; x < fine.width; ++x)
            fine.bed[z * fine.width + x] =
                std::ceil(Terrain::relief(land, {(x + x0) * dx, (z + z0) * dx}) / dx) * dx;
    for (std::size_t i = 0; i < surface->columns.size(); ++i) {
        if (!surface->exposed[i])
            continue;
        auto const &c = surface->columns[i];
        auto const j = (c.z - z0) * fine.width + c.x - x0;
        fine.bed[j] = c.y * dx;
        auto const inv = c.depth > 1e-5 ? 1. / c.depth : 0.;
        fine.cells[j] = {c.depth, c.discharge_x * inv, c.discharge_z * inv, 0};
    }
    double const duration = 1. / cfg.hydrology.tick_rate;
    auto const budget = 1000. * duration / cfg.hydrology.time_scale;
    std::cout
        << std::format(
               "snapshot: {} columns, {}x{} patch, {:.2f} m3; {:.2f} ms per {:.3f} s at {}x\n",
               surface->columns.size(), fine.width, fine.height, fine.volume(), budget, duration,
               cfg.hydrology.time_scale)
        << std::flush;
    for (int factor : {16, 8, 4, 2, 1}) {
        auto init = factor == 1 ? fine : restrict_patch(fine, factor);
        check(std::abs(init.volume() - fine.volume()) < 1e-9 * fine.volume(),
              "coarsening lost water");
        double error = 0;
        for (int z = 0; z < fine.height; ++z)
            for (int x = 0; x < fine.width; ++x)
                error += std::abs(fine.cells[z * fine.width + x].h -
                                  init.cells[z / factor * init.width + x / factor].h);
        for (int workers : {1, 8}) {
            std::array<double, 3> times{};
            int count = 0;
            for (auto &ms : times) {
                auto state = init;
                auto const t = advance(state, duration, workers);
                count = t.steps;
                ms = t.ms;
            }
            std::ranges::sort(times);
            std::cout << std::format("dx={} cells={} projection={:.2f}% workers={} steps={} "
                                     "median={:.2f} ms range={:.2f}..{:.2f} budget={:.2f}x\n",
                                     init.dx, init.cells.size(),
                                     50 * error * dx * dx / fine.volume(), workers, count, times[1],
                                     times[0], times[2], times[1] / budget)
                      << std::flush;
        }
    }
}
