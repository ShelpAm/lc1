#include "lc1/game/terrain/terrain.hpp"
#include "lc1/game/physics/character-motion.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/session/game-server.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/check.hpp"
#include "support/client.hpp"
#include "support/save-slot.hpp"
#include "support/valley.hpp"
#include <algorithm>
#include <bit>
#include <fstream>
#include <glm/glm.hpp>
#include <rfl/yaml.hpp>
#include <set>

namespace tests {
using namespace lc1;

namespace {
Continent plain(float z = 0)
{
    return Continent{ContinentData{
        .origin = {-32, z - 32},
        .tile_size = 16,
        .tiles = std::vector(4, std::vector<TileData>(4)),
        .spawn = {0, 0, z},
        .patches = {},
        .blocks = {},
        .regions = {{RegionId{1}, "Plain", RegionType::Plain}},
        .locations = {},
        .roads = {},
    }};
}

TerrainEdit const tunnel{{-10, -4, 4}, {10, -4, 4}, 1.15F, 10};

Continent channel(float upstream = 2, float downstream = 1)
{
    auto tiles = std::vector(4, std::vector<TileData>(4, {RegionId{1}, 3}));
    tiles[2][1] = {RegionId{1}, 0, upstream};
    tiles[2][2] = {RegionId{1}, 0, downstream};
    return Continent{ContinentData{.origin = {-32, -32},
                                   .tile_size = 16,
                                   .tiles = std::move(tiles),
                                   .spawn = {0, 3, 16},
                                   .patches = {},
                                   .blocks = {},
                                   .locations = {},
                                   .roads = {}}};
}
} // namespace

void terrain_edits()
{
    auto const continent = plain();
    Terrain t;
    auto const before = t;
    auto dirty = t.edit(continent, tunnel);
    check(std::ranges::find(dirty, ChunkCoord{-1, -1, 0}) != dirty.end() &&
              std::ranges::find(dirty, ChunkCoord{0, -1, 0}) != dirty.end(),
          "both sides of seam invalidated");
    for (int i = -40; i <= 40; ++i) {
        check(t.sample(continent, {i, -16, 16}).density > 0, "continuous tunnel");
        check(before.sample(continent, {i, -16, 16}).density < 0, "previous snapshot unchanged");
    }
    check(t.edit(continent, tunnel).empty(), "repeat cut is idempotent");
    auto const roof = WorldCollision{continent, {}, {}, &t}.ceiling_above({0, -4, 4}, 8, 0.75F);
    check(roof && *roof > -4 && *roof < -2, "wide sweep finds the excavated roof across the seam");
    auto const cut = t;
    t.edit(continent, {{0, -5.25F, 4}, {0, -4, 4}, 0.6F, 0, TerrainMaterial::Soil});
    check(t.sample(continent, {0, -16, 16}).material == TerrainMaterial::Soil &&
              cut.sample(continent, {0, -16, 16}).material == TerrainMaterial::Air,
          "backfill only changes new snapshot");
    check(t.sample(continent, {0, -16, 19}).density > 0, "backfill has finite reach");
}

void terrain_materials()
{
    auto const continent = plain();
    Terrain t;
    // Support the target layer from below so this test isolates tool occlusion.
    t.edit(continent, {{-1, 0.25F, 1}, {1, 0.25F, 1}, 0.51F, 0, TerrainMaterial::Soil});
    t.edit(continent, {{-1, 1, 1}, {1, 1, 1}, 0.29F, 0, TerrainMaterial::Soil});
    t.edit(continent, {{0, 1.5F, 1}, {0, 1.5F, 1}, 0.26F, 0, TerrainMaterial::Rock});
    TerrainEdit brush{{0, 2, 1}, {0, 0.75F, 1}, 1, 1};
    t.edit(continent, brush);
    t.edit(continent, brush);
    check(t.sample(continent, {0, 6, 4}).material == TerrainMaterial::Rock, "hard rock intact");
    check(t.sample(continent, {0, 4, 4}).material == TerrainMaterial::Soil,
          "soil protected by rock");
    check(t.sample(continent, {-3, 4, 4}).material == TerrainMaterial::Air, "exposed soil removed");
    brush.power = 10;
    t.edit(continent, brush);
    check(t.sample(continent, {0, 4, 4}).material == TerrainMaterial::Air,
          "strong tool breaks through");
}

void terrain_surface()
{
    auto const continent = plain();
    Terrain t;
    t.edit(continent, tunnel);
    auto seam = [&](int x) {
        std::set<std::pair<float, float>> vertices;
        for (auto const &tri : t.surface(continent, {x, -1, 0})) {
            auto const normal = glm::cross(tri.b - tri.a, tri.c - tri.a);
            check(glm::dot(normal, normal) > 0, "nondegenerate surface");
            for (auto p : {tri.a, tri.b, tri.c})
                if (p.x == 0 && p.y < -1) {
                    check(glm::dot(normal, glm::vec3{0, -4, 4} - p) > 0, "outward tunnel normals");
                    auto const smooth = t.surface_normal(continent, p);
                    check(glm::dot(smooth, glm::normalize(glm::vec3{0, -4, 4} - p)) > 0.99F,
                          "interpolated normals follow the rounded passage at a chunk boundary");
                    vertices.emplace(p.y, p.z);
                }
        }
        return vertices;
    };
    auto right = seam(0);
    check(!right.empty() && right == seam(-1),
          "shared seam samples match across negative boundary");
}

void tunnel_collision()
{
    auto const continent = plain();
    Terrain t;
    t.edit(continent, tunnel);
    WorldCollision collision{continent, {}, {}, &t};
    auto const support =
        collision.support_below({0, -4, 4}, std::numeric_limits<float>::max(), 0.3F);
    check(support && support->height < -5, "unbounded drop finds tunnel floor");
    auto const roof = collision.ceiling_above({0, -4, 4}, 2, 0.3F);
    check(roof && *roof < -2.8F, "tunnel ceiling");
    check(collision.camera_fraction({0, -4, 4}, {1, -4, 4}, 0.1F) == 1,
          "camera travels underground");
    check(collision.camera_fraction({0, -4, 4}, {0, 2, 4}, 0.1F) < 0.2F, "camera stopped by roof");
    glm::vec3 p{0, support->height, 4};
    CharacterBody body{};
    CharacterMotion motion{collision, body, p};
    check(motion.on_ground(), "character rests inside tunnel");
    motion.request_jump();
    float const bottom = p.y;
    float top = bottom;
    for (int i = 0; i < 60; ++i) {
        motion.update(1.F / 60, collision, body, p, {0, 0, 0});
        top = std::max(top, p.y);
    }
    check(top > bottom && top + body.height <= *roof + 0.002F, "jump blocked by cave roof");
    check(motion.on_ground() && std::abs(p.y - bottom) < 0.002F, "jump lands on original floor");
    auto const moved = collision.move(p, {0, 4}, body.half_width, body.height);
    check(moved.z < 5.2F, "cannot walk through cave wall");
}

void terrain_backfill()
{
    auto const continent = plain();
    Terrain t;
    TerrainEdit brush{{-1, 0, 2}, {1, 0, 2}, 1.25F, 10};
    t.edit(continent, brush);
    auto const lip = WorldCollision{continent, {}, {}, &t}.terrain_below({0, 1, 3.5F}, 2, 0);
    check(lip && lip->height < 0 && lip->height > -Terrain::spacing,
          "the flat exterior rolls down into the cut within the top cell");
    check(t.edit(continent, brush).empty(), "repeating the cut does not erode the rim");
    brush.fill = TerrainMaterial::Soil;
    t.edit(continent, brush);
    for (auto const &[a, b, c] : t.surface(continent, {0, -1, 0}))
        check(std::min({a.y, b.y, c.y}) >= 0, "no internal sheet at coincident brush boundaries");
}

void pit_rim()
{
    auto const continent = plain(64);
    CharacterBody const body;
    for (glm::vec3 center : {glm::vec3{-3.5F, -0.25F, 65}, glm::vec3{-3.25F, -0.5F, 65}}) {
        Terrain terrain;
        terrain.edit(continent, {center, center, 0.5F, 10});
        WorldCollision const collision{continent, {}, {}, &terrain};
        // Replay the reported contact, including the residual substep of a 60 Hz tick.
        constexpr float speed = 9.095309F;
        constexpr float tick = 1.F / 60;
        glm::vec3 p{-3.176876F, 0, 64.800255F + speed * tick};
        CharacterMotion motion{collision, body, p};
        for (int i = 0; i < 12; ++i) {
            motion.update(tick, collision, body, p, {0, 0, -speed});
            if (i == 0)
                check(motion.on_ground() && std::abs(p.y) < 0.0001F,
                      "the footprint still rests on the flat lip of the pit");
            check(collision.can_stand(p, body.half_width, body.height),
                  "a step across a cut rim must leave the body clear of the wall");
        }
        check(p.z < 64, "the character crosses the rim");
    }

    // A diagonal slide can begin closer to the bank than the contact gap.
    Terrain terrain;
    glm::vec3 const center{-3.25F, -0.5F, 65};
    terrain.edit(continent, {center, center, 1.5F, 10});
    WorldCollision const collision{continent, {}, {}, &terrain};
    glm::vec3 const direction(std::cos(4.97), 0, std::sin(4.97));
    auto p = glm::vec3{center.x, 0, center.z} - direction * 2.F;
    CharacterMotion motion{collision, body, p};
    for (int i = 0; i < 40; ++i) {
        motion.update(0.01666666F, collision, body, p, direction * 9.F);
        check(collision.can_stand(p, body.half_width, body.height),
              "sliding along a bank preserves clearance");
    }
}

void ridge_traversal()
{
    auto const continent = valley_fixture();
    WorldCollision const collision{continent};
    CharacterBody body;
    glm::vec3 p{183, 0, 70};
    CharacterMotion motion{collision, body, p};
    for (int i = 0; i < 220; ++i) {
        if (i % 53 == 0)
            motion.request_jump();
        motion.update(1.F / 60, collision, body, p, {9, 0, 0});
        check(collision.can_stand(p, body.half_width, body.height),
              "jumping uphill leaves a legal next step");
    }
    check(p.x > 210 && p.y > 3, "the character makes progress up the slope");
}

void cave_traversal()
{
    // Keep the mouth and ridge fixed so the two glancing contact cases
    // continue to exercise the same geometry if the demo continent changes.
    Continent const continent{
        ContinentData{.origin = {160, 64},
                      .tile_size = 16,
                      .tiles = std::vector(6, std::vector<TileData>(10)),
                      .spawn = {170, 0, 100},
                      .patches = {},
                      .blocks = {},
                      .locations = {},
                      .roads = {},
                      .hills = {{{240, -125}, 52, 16, glm::vec2{240, 190}, 7}},
                      .tunnels = {{{184, 2, 100}, {296, 2, 100}, 2.25F}}}};
    WorldCollision const collision{continent};
    // A tall body can clear the ridge even when its entire footprint spans the tunnel.
    check(collision.can_stand({240, 17, 100}, 18, 108), "clear above the ridge");
    auto const summit = collision.support_below({240, 37, 100}, 42, 18);
    check(summit && std::abs(summit->height - 16) < 0.001F,
          "long downward sweep finds the ridge before the tunnel");
    auto const roof = collision.ceiling_above({240, 2, 100}, 10, 1);
    check(roof && *roof > 3 && *roof < 5, "wide sweep detects the tunnel ceiling");
    CharacterBody body;
    for (int k : {18, 50, 74}) {
        float const offset = 0.1F * k - 5;
        glm::vec3 p{196, 0, 100 + offset};
        auto const floor = collision.terrain_below(p + glm::vec3(0, 5, 0), 10, body.half_width);
        check(floor.has_value(), "approach has a floor");
        p.y = floor->height;
        CharacterMotion motion{collision, body, p};
        for (int i = 0; i < 200; ++i) {
            if (i % 47 == 22)
                motion.request_jump();
            motion.update(1.F / 60, collision, body, p, {9, 0, -offset * 0.55F});
            check(collision.can_stand(p, body.half_width, body.height),
                  "grazing the cave mouth must preserve clearance");
        }
        if (k == 50)
            check(p.x > 220 && p.y < 2, "centre route enters the tunnel");
    }
}

void terrain_generated()
{
    auto const world = valley_fixture();
    Terrain const terrain;
    WorldCollision collision{world};
    check(terrain.empty(), "authored caves require no edited Bricks");
    auto const floor = collision.support_below({240, 2, 100}, 4);
    auto const exterior = world.exterior({240, 100}).value();
    auto const top = collision.support_below({240, exterior.height + 1, 100}, 3);
    auto const ceiling = collision.ceiling_above({240, 2, 100}, 4, 0);
    check(floor && ceiling && top && ceiling.value() - floor->height > 3 && top->height > *ceiling,
          "unmodified world supports a tunnel and a hill at the same XZ");
    check(collision.can_stand({240, floor->height, 100}, 0.3F, 1.8F),
          "natural cave floor is walkable");
}

void terrain_stability()
{
    auto const continent = plain();
    Terrain t;
    for (float x : {-1.F, 1.F})
        t.edit(continent, {{x, 0, 2}, {x, 2, 2}, 0.2F, 0, TerrainMaterial::Rock});
    t.edit(continent, {{-1, 2, 2}, {1, 2, 2}, 0.2F, 0, TerrainMaterial::Rock});
    t.edit(continent, {{-1, 1, 2}, {-1, 1, 2}, 0.4F, 10});
    check(t.sample(continent, {0, 8, 8}).material == TerrainMaterial::Rock,
          "one pillar supports the bridge");
    t.edit(continent, {{1, 1, 2}, {1, 1, 2}, 0.4F, 10});
    check(t.sample(continent, {0, 8, 8}).material == TerrainMaterial::Air,
          "cutting last support drops bridge");
    bool landed = false;
    for (int y = 0; y < 8; ++y)
        landed |= t.sample(continent, {0, y, 8}).material == TerrainMaterial::Rock;
    check(landed, "disconnected rock lands below");
    t.edit(continent, {{4, 2, 3}, {4, 2, 3}, 0.18F, 0, TerrainMaterial::Sand});
    check(t.sample(continent, {16, 0, 12}).material == TerrainMaterial::Sand,
          "unsupported sand settles on ground");
}

void terrain_simulation()
{
    GameServer server{fixtures / "saves/01", dialog_catalog, fixtures};
    auto &simulation = server.simulation();
    GameClient client{server.endpoint(), fixtures, dialog_catalog};
    select_character(client, {1});
    auto const before = simulation.snapshot();
    simulation.edit_terrain({{-1, -4, 4}, {1, -4, 4}, 0.75F, 10});
    simulation.edit_terrain({{0, -5, 4}, {0, -4, 4}, 0.35F, 0, TerrainMaterial::Soil});
    auto const saved = simulation.save_data().get();
    auto const after = wait_frame(client, [&](auto const &s) {
        return s.terrain.records() == saved.session.terrain.value();
    });
    check(before->terrain.empty() &&
              after.terrain.sample(simulation.continent(), {0, -16, 16}).material ==
                  TerrainMaterial::Soil &&
              after.terrain.sample(simulation.continent(), {-4, -16, 16}).material ==
                  TerrainMaterial::Air,
          "simulation applies both edits in order");
    check(saved.session.terrain.value() == after.terrain.records(),
          "tick publishes same edits to view and save");
}

void terrain_save()
{
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const previous = capture_world(world);
    world.edit_terrain(tunnel);
    auto const current = capture_world(world);
    check(previous.terrain.empty() && !current.terrain.empty(), "snapshots isolate edits");
    Save::write(slot.directory(), world.snapshot());
    GameWorld restored{Save{slot.directory()}, dialog_catalog, fixtures};
    check(restored.terrain().records() == current.terrain.records(),
          "terrain survives binary world round trip");
    check(restored.terrain().sample(restored.continent(), {-1, -16, 16}).density > 0,
          "restored tunnel open");
    auto const binary = slot.directory() / "terrain.bin";
    auto const metadata = slot.directory() / "session.yaml";
    auto const saved = world.snapshot();
    auto const size = std::filesystem::file_size(binary);
    check(size > 16, "edited terrain has a binary payload");
    auto reject = [&] {
        try {
            Save unexpected{slot.directory()};
        }
        catch (Error const &error) {
            check(std::string_view(error.what()).contains("terrain"),
                  "diagnostic identifies terrain");
            return;
        }
        check(false, "damaged binary must not silently reset the terrain");
    };
    std::filesystem::resize_file(binary, size - 1);
    reject();
    // Legacy formats: no edits, one catchment, one metre of water at the origin.
    for (int version : {2, 3, 4, 5, 6, 7}) {
        std::ofstream old{binary, std::ios::binary | std::ios::trunc};
        old.write("LC1T", 4);
        auto little = [&](std::uint64_t value, int bytes) {
            for (int i = 0; i < bytes; ++i)
                old.put(static_cast<char>((value >> (8 * i)) & 255));
        };
        little(version, 4);
        little(0, 8);
        little(2, 8); // steps
        if (version >= 3)
            little(750'000'000, 8);
        if (version >= 6)
            little(std::bit_cast<std::uint64_t>(.75), 8);
        little(0, 8); // remainder
        little(0, 8); // vapor
        little(1, 8); // catchment count
        little(0, 8); // runoff
        if (version >= 5) {
            little(std::bit_cast<std::uint64_t>(2.), 8);
            little(std::bit_cast<std::uint64_t>(3.), 8);
        }
        little(1, 8); // column count
        for (int axis = 0; axis < 3; ++axis)
            little(0, 4);
        if (version >= 7)
            little(std::bit_cast<std::uint64_t>(1.), 8);
        else
            little(std::bit_cast<std::uint32_t>(1.F), 4);
        if (version >= 4)
            little(0, 8); // horizontal discharge
        old.close();
        Save const loaded{slot.directory()};
        if (version >= 5)
            check(loaded.water().reserves == std::vector<BasinWater>{{2, 3}},
                  "legacy reserves survive");
        check(loaded.water().elapsed_ns == (version == 2 ? 500'000'000 : 750'000'000) &&
                  loaded.water().weather_seconds == (version == 2 ? .5 : .75) &&
                  loaded.water().columns == std::vector<WaterColumn>{{0, 0, 0, 1.F}},
              "legacy water retains time and depth and starts at rest");
    }
    std::filesystem::remove(binary);
    reject();
    {
        std::ofstream legacy{metadata};
        rfl::yaml::write(saved.session, legacy);
    }
    Save const legacy{slot.directory()};
    check(legacy.terrain().records() == current.terrain.records(),
          "legacy YAML preserves all edits");
    Save::write(slot.directory(), legacy.data());
    check(Save{slot.directory()}.terrain().records() == current.terrain.records(),
          "resaving migrates legacy terrain");
    auto cleared = legacy.data();
    cleared.session.terrain.value().clear();
    Save::write(slot.directory(), cleared);
    check(Save{slot.directory()}.terrain().empty(), "overwriting a slot clears old edits");
}

void water_inertia()
{
    auto land = plain();
    Terrain terrain;
    Hydrology h;
    h.load(land, terrain, {});
    auto pool = h.save();
    int bottom = 0;
    while (terrain.sample(land, {0, bottom, 0}).density < 0)
        ++bottom;
    while (terrain.sample(land, {0, bottom - 1, 0}).density >= 0)
        --bottom;
    for (int x = -6; x <= 6; ++x)
        for (int z = -6; z <= 6; ++z)
            pool.columns.push_back({x, bottom, z, .5F});

    for (int direction : {-1, 1}) {
        for (auto &c : pool.columns)
            c.discharge_x = c.x == 0 && c.z == 0 ? direction * .1F : 0.F;
        h.load(land, terrain, pool, {.tick_rate = 4}, {.surface_evaporation = 0});
        h.update(land, terrain, .25F);
        double depth_sum = 0;
        float downstream = 0, upstream = 0;
        for (auto const &c : h.surface()->columns) {
            depth_sum += c.depth;
            if (c.z == 0 && c.x == direction)
                downstream = c.depth;
            if (c.z == 0 && c.x == -direction)
                upstream = c.depth;
        }
        check(downstream > .5F && upstream < .5F, "a current carries water across a level surface");
        check(std::abs(depth_sum - pool.columns.size() * .5) < .0001, "current conserves volume");
    }

    // A translating patch on a dry plain should travel u*tau*(1-exp(-t/tau))
    // under linear drag. The per-face volume limiter clips the fastest front.
    pool.columns.clear();
    for (int x = -3; x <= 3; ++x)
        for (int z = -3; z <= 3; ++z)
            pool.columns.push_back({x, bottom, z, .5F, .4F, 0.F});
    for (auto rate : {1U, 4U, 16U}) {
        h.load(land, terrain, pool, {.tick_rate = rate, .inertia_decay_seconds = .5},
               {.surface_evaporation = 0});
        h.update(land, terrain, 2);
        double mass = 0, moment = 0, lateral = 0;
        for (auto const &c : h.surface()->columns) {
            check(c.depth > 0 && std::isfinite(c.discharge_x) && std::isfinite(c.discharge_z),
                  "advancing front keeps positive depth and finite discharge");
            mass += c.depth;
            moment += c.depth * c.x * Terrain::spacing;
            lateral += c.depth * c.z * Terrain::spacing;
        }
        check(std::abs(mass - 24.5) < .0001, "advancing front conserves water");
        check(std::abs(moment / mass - .4 * (1 - std::exp(-4.))) < .05 &&
                  std::abs(lateral / mass) < .01,
              "drag slows a moving patch without sideways drift across step sizes");
    }
    // Receding water over a fully submerged bed must not accumulate a
    // vertical trail of unreachable wet-bank samples in the middle of a lake.
    for (auto &c : pool.columns) {
        c.depth = c.x == 0 && c.z == 0 ? 6. : 4.;
        c.discharge_x = 0;
    }
    h.load(land, terrain, pool);
    h.update(land, terrain, .25F);
    check(h.surface()->depth_at({0, bottom * Terrain::spacing, 0}) < 6.F &&
              std::ranges::none_of(h.surface()->damp,
                                   [](auto mark) { return mark.x == 0 && mark.z == 0; }),
          "an interior waterline leaves no wet bank in midair");

    // A deep release in a broad pool must propagate across multiple fine
    // samples in one tick, without losing mass at the surrounding shoreline.
    pool.columns.clear();
    double initial = 0;
    for (int x = -48; x < 48; ++x)
        for (int z = -48; z < 48; ++z) {
            double depth = x < 0 ? 4. : 1.;
            initial += depth;
            pool.columns.push_back({x, bottom, z, depth});
        }
    h.load(land, terrain, pool, {.mixed_swe = true}, {.surface_evaporation = 0});
    h.update(land, terrain, .25F);
    auto const &wave = h.surface()->columns;
    auto front = std::ranges::find_if(wave, [](auto const &c) { return c.x == 4 && c.z == 0; });
    check(front != wave.end() && front->depth > 1 && front->discharge_x > 0,
          "a flood carries momentum beyond the first fine cell");
    h.update(land, terrain, 1.5F);
    double remaining = 0;
    for (auto const &c : h.surface()->columns) {
        check(c.depth > 0 && std::isfinite(c.discharge_x) && std::isfinite(c.discharge_z),
              "mixed flood stays physical");
        remaining += c.depth;
    }
    check(std::abs(remaining - initial) < 1e-6, "mixed shoreline conserves volume");

    // Uniform flow has no pressure gradient in the interior.
    pool.columns.clear();
    for (int x = -12; x <= 12; ++x)
        for (int z = -12; z <= 12; ++z)
            pool.columns.push_back({x, bottom, z, .5F, .1F, 0.F});
    for (auto rate : {1U, 4U, 16U}) {
        h.load(land, terrain, pool, {.tick_rate = rate, .inertia_decay_seconds = .5},
               {.surface_evaporation = 0});
        h.update(land, terrain, 1);
        auto const &columns = h.surface()->columns;
        auto const center =
            std::ranges::find_if(columns, [](auto const &c) { return c.x == 0 && c.z == 0; });
        check(center != columns.end() && std::abs(center->depth - .5F) < .0001F &&
                  std::abs(center->discharge_x - .1 * std::exp(-2.)) < .0001,
              "uniform flow decays exponentially independent of the step size");
    }
}

void water_cycle()
{
    // Both 64 m tiles drain into the lower one. Stored runoff there can
    // evaporate across the catchment, but never beyond the available volume.
    Continent valley{ContinentData{.origin = {-64, -32},
                                   .tile_size = 64,
                                   .tiles = std::vector(1, std::vector<TileData>(2)),
                                   .spawn = {0, 0, 0},
                                   .patches = {},
                                   .blocks = {},
                                   .locations = {},
                                   .roads = {},
                                   .hills = {{{-32, 0}, 16, 8}}}};
    Hydrology drainage;
    drainage.load(valley, {}, WaterState{.runoff = {0, 3}}, {},
                  {.land_evaporation = 1. / 4096,
                   .temperature = 20,
                   .daily_amplitude = 0,
                   .lapse_rate = 0,
                   .relative_humidity = .5,
                   .wind_speed = 2});
    drainage.update(valley, {}, 1);
    auto const first = drainage.save();
    check(first.vapor == 2 && first.runoff[1] == 1, "terminal basin covers both drainage tiles");
    drainage.update(valley, {}, 1);
    auto const second = drainage.save();
    check(second.vapor == 3 && second.runoff[1] == 0, "evaporation conserves stored runoff");

    auto land = plain();
    Terrain terrain;
    terrain.edit(land, {{0, 0, 0}, {0, -1, 0}, 1, 10});
    terrain.edit(land, {{-2, -4, 0}, {2, -4, 0}, 0.75F, 10});
    Hydrology h;
    h.load(land, terrain, {});
    auto initial = h.save();
    // A still pool isolates evaporation from transport. Rain falls into the
    // catchment, not directly onto this unedited cell.
    {
        auto flat = plain();
        Hydrology pool;
        WeatherSettings climate{.cycle_seconds = 16,
                                .rain_start = 2,
                                .rain_duration = 8,
                                .rain_per_second = .00001,
                                .land_evaporation = 0,
                                .surface_evaporation = .01,
                                .rain_evaporation_scale = .5,
                                .temperature = 20,
                                .daily_amplitude = 0,
                                .lapse_rate = 0,
                                .relative_humidity = .5,
                                .wind_speed = 2};
        pool.load(flat, {}, WaterState{.runoff = {0}, .columns = {{0, 0, 0, 1.F}}},
                  {.time_scale = 0}, climate);
        float losses[10]{};
        for (int i = 0; i < 10; ++i) {
            auto const depth = pool.surface()->columns.front().depth;
            pool.update(flat, {}, 1);
            losses[i] = depth - pool.surface()->columns.front().depth;
            check(pool.surface()->raining == (i >= 1 && i < 9),
                  "weather advances when flow is paused");
        }
        check(pool.save().step == 0 && std::abs(losses[0] - .01F) < 1e-6F &&
                  std::abs(losses[5] - .005F) < 1e-6F,
              "peak rain reduces evaporation without stopping it");
        for (int i = 2; i <= 5; ++i)
            check(losses[i] < losses[i - 1] && losses[10 - i] < losses[11 - i],
                  "evaporation fades into and out of rain");
    }
    // At the reference rate a single second is below one float ULP in a
    // deep lake. Tiny losses must still reach the atmospheric reservoir.
    {
        auto const flat = plain();
        Hydrology lake;
        WeatherSettings climate{.rain_duration = 0,
                                .temperature = 20,
                                .daily_amplitude = 0,
                                .lapse_rate = 0,
                                .relative_humidity = .5,
                                .wind_speed = 2};
        lake.load(flat, {}, WaterState{.runoff = {0}, .columns = {{0, 0, 0, 8}}}, {.time_scale = 0},
                  climate);
        lake.update(flat, {}, 60);
        auto const after = lake.save();
        auto const lost = 60 * climate.surface_evaporation;
        check(std::abs(after.columns[0].depth - (8 - lost)) < 1e-12 &&
                  std::abs(after.vapor - lost * .0625) < 1e-12,
              "small evaporation increments accumulate in deep water");
        climate.relative_humidity = 1;
        lake.load(flat, {}, after, {.time_scale = 0}, climate);
        lake.update(flat, {}, 60);
        check(lake.save().vapor == after.vapor, "saturated air stops evaporation");
    }
    for (double scale : {0., .125, 1., 16., 64.}) {
        Hydrology water;
        WeatherSettings climate{.cycle_seconds = 6,
                                .rain_start = 2,
                                .rain_duration = 2,
                                .rain_per_second = .00001,
                                .land_evaporation = 0};
        water.load(land, {}, WaterState{.vapor = 1, .runoff = {0}}, {.time_scale = scale}, climate);
        water.update(land, {}, 1.75F);
        check(!water.surface()->raining, "no early rain at high water speeds");
        water.update(land, {}, .25F);
        check(water.surface()->raining && std::abs(water.save().vapor - (1 - .00001 * 4096)) < 1e-9,
              "rain starts and transfers the same volume at every flow speed");
        water.update(land, {}, 2);
        check(!water.surface()->raining && water.save().step == std::uint64_t(16 * scale),
              "only flow ticks scale with water speed");
    }
    Hydrology short_cycle;
    short_cycle.load(land, terrain, initial, {.tick_rate = 60},
                     {.cycle_seconds = 6, .rain_start = 2, .rain_duration = 1});
    short_cycle.update(land, terrain, 2);
    check(short_cycle.surface()->raining && short_cycle.save().elapsed_ns == 2000000000ULL,
          "60 Hz reaches the exact rainfall boundary");
    short_cycle.update(land, terrain, 1);
    check(!short_cycle.surface()->raining, "configured rainfall ends");
    short_cycle.update(land, terrain, 5);
    check(short_cycle.surface()->raining, "configured rainfall repeats");
    Hydrology fast;
    fast.load(land, terrain, initial, {.time_scale = 2, .tick_rate = 8});
    fast.update(land, terrain, 19.9375F);
    check(!fast.surface()->raining, "dry before simulation second 20");
    fast.update(land, terrain, 0.0625F);
    check(fast.surface()->raining, "rain starts at simulation second 20");
    Hydrology resumed;
    fast.update(land, terrain, 0.05F);
    resumed.load(land, terrain, fast.save(), {.tick_rate = 16});
    resumed.update(land, terrain, 0.025F);
    check(resumed.surface()->raining && resumed.save().elapsed_ns == 40125000000ULL,
          "step change retains weather and pending time");
    auto total = [](WaterState const &s) {
        double amount = s.vapor;
        for (auto v : s.runoff)
            amount += v;
        for (auto const &r : s.reserves)
            amount += r.groundwater + r.snow;
        for (auto const &c : s.columns)
            amount += c.depth * Terrain::spacing * Terrain::spacing;
        return amount;
    };
    h.update(land, terrain, 39.5F);
    auto wet = h.surface();
    // The pit floor is at -2 m. Direct rainfall must wet it without
    // supplying the quarter metre previously diverted from the entire tile.
    check(wet->raining && wet->depth_at({0, -2.F, 0}) > 0 && wet->depth_at({0, -1.75F, 0}) == 0,
          "direct rainfall wets the pit floor without flooding it");
    check(wet->depth_at({0, -4.5F, 0}) == 0, "rock keeps the lower cave dry");
    check(std::abs(total(h.save()) - total(initial)) < 0.001,
          "rain transfers water from the atmosphere");
    auto const vapor = h.save().vapor;
    h.update(land, terrain, 30);
    check(!h.surface()->raining && h.save().vapor > vapor,
          "evaporation replenishes the atmosphere");
    // Start the flooding case with a reservoir filled to -0.25 m.
    // Rain alone cannot supply that volume in one shower.
    auto pool = h.save();
    pool.columns.clear();
    for (int x = -4; x <= 4; ++x)
        for (int z = -4; z <= 4; ++z) {
            int y = 0;
            while (terrain.sample(land, {x, y - 1, z}).density >= 0)
                --y;
            if (y < -1)
                pool.columns.push_back({x, y, z, (-1 - y) * Terrain::spacing});
        }
    h.load(land, terrain, pool);
    check(h.surface()->depth_at({0, -1.75F, 0}) > 0 && h.surface()->depth_at({0, -4.5F, 0}) == 0,
          "the full reservoir stays above intact rock");
    terrain.edit(land, {{0, -1, 0}, {0, -4, 0}, 0.6F, 10});
    h.reshape(land, terrain);
    h.update(land, terrain, 4);
    check(h.surface()->depth_at({0, -4.5F, 0}) > 0, "opening the shaft floods the lower chamber");
    check(wet->depth_at({0, -4.5F, 0}) == 0, "older snapshots remain dry");
    auto saved = h.save();
    Hydrology restored;
    restored.load(land, terrain, saved);
    h.update(land, terrain, 2.5F);
    restored.update(land, terrain, 2.5F);
    check(h.save().columns == restored.save().columns, "water resumes deterministically");
}

void dry_excavation()
{
    auto land = plain();
    Terrain t;
    Hydrology h;
    h.load(land, t, {});
    h.update(land, t, 41);
    auto prior = h.save();
    check(!h.surface()->raining && prior.runoff.front() > 0, "fixture retains runoff after rain");
    t.edit(land, {{0, 0, 0}, {0, -1, 0}, 1, 10});
    h.reshape(land, t);
    h.update(land, t, 10);
    check(h.surface()->columns.empty(), "a new pit cannot collect yesterday's rain from the basin");
    h.update(land, t, 90);
    check(h.surface()->raining && !h.surface()->columns.empty(), "an open pit catches new rain");
    double volume = 0;
    for (auto const &c : h.surface()->columns)
        volume += c.depth * Terrain::spacing * Terrain::spacing;
    check(volume < 0.001, "two seconds of direct rain cannot deliver a whole catchment's runoff");
}

void spring_source()
{
    Continent land{ContinentData{
        .origin = {-32, -32},
        .tile_size = 16,
        .tiles = std::vector(4, std::vector<TileData>(4)),
        .spawn = {10, 0, 10},
        .patches = {},
        .blocks = {},
        .locations = {},
        .roads = {},
        .rivers = {{{0, -6}, {0, 0}, 1.75F, 1.25F, 0.02F}, {{0, 0}, {0, 6}, 1.75F, 1.25F}}}};
    Terrain t;
    Hydrology h;
    h.load(land, t, {});
    auto state = h.save();
    state.columns.clear();
    state.reserves = {{.groundwater = 1000}};
    h.load(land, t, state);
    h.update(land, t, .25F);
    check(std::ranges::any_of(h.surface()->velocity, [](auto v) { return glm::length(v) > 0; }),
          "a discharging source transports water into adjacent cells");
    check(h.surface()->springs.size() == 1, "a charged spring emits during a dry spell");
    auto const vent = h.surface()->springs.front();
    check(std::ranges::any_of(h.surface()->columns,
                              [&](auto const &c) {
                                  return (c.x * Terrain::spacing - vent.x) * c.discharge_x +
                                             (c.z * Terrain::spacing - vent.z) * c.discharge_z >
                                         0;
                              }),
          "the first water entering a dry cell carries momentum away from the spring");
    for (auto c : h.surface()->columns)
        check(c.z * Terrain::spacing < -5, "channel joints cannot replenish an empty river");
    check(std::abs(h.save().reserves.front().groundwater - 999.995) < 1e-7,
          "spring discharge is debited from storage");
    // Increasing the rating must change actual discharge, even above the
    // river bank. All settings start with exactly the same aquifer.
    for (float rate : {1.F, 10.F, 100.F}) {
        Continent fan{ContinentData{.origin = {-32, -32},
                                    .tile_size = 16,
                                    .tiles = std::vector(4, std::vector<TileData>(4)),
                                    .spawn = {10, 0, 10},
                                    .patches = {},
                                    .blocks = {},
                                    .locations = {},
                                    .roads = {},
                                    .rivers = {{{0, 0}, {0, 6}, 2, 1.25F, rate, {0, 0}, 1.5F}}}};
        Hydrology source;
        source.load(fan, t, {});
        auto const initial = source.save();
        source.update(fan, t, .25F);
        auto const after = source.save();
        double const released = initial.reserves[0].groundwater - after.reserves[0].groundwater;
        check(std::abs(initial.reserves[0].groundwater - 4096 * .15 * 8) < 1e-8 &&
                  std::abs(released - .25 * rate) < 1e-8,
              "a distributed vent delivers its rating without manufacturing groundwater");
    }
    // Isolate the pressure law by suppressing horizontal transfers. At
    // equilibrium the aquifer and surface heads must meet above the bank.
    {
        auto const capacity = 4096. * WeatherSettings{}.specific_yield;
        auto pressurized = state;
        pressurized.reserves[0].groundwater = 3 * capacity;
        Hydrology well;
        well.load(land, t, pressurized, {.flow_rate = 0},
                  {.rain_per_second = 0, .surface_evaporation = 0});
        well.update(land, t, 8);
        auto const rise = well.save();
        check(rise.columns.size() == 1 && rise.columns[0].depth + vent.y > 0,
              "a pressurized spring can flood above its authored river bank");
        well.update(land, t, 80);
        auto const balanced = well.save();
        check(std::abs(balanced.columns[0].depth - balanced.reserves[0].groundwater / capacity) <
                  1e-8,
              "backpressure brings the surface and groundwater to equal head");
        check(std::abs(balanced.columns[0].depth * .0625 + balanced.reserves[0].groundwater -
                       pressurized.reserves[0].groundwater) < 1e-8,
              "spring discharge conserves volume");
        pressurized.reserves[0].groundwater = capacity * .25;
        well.load(land, t, pressurized, {.flow_rate = 0});
        well.update(land, t, .25F);
        check(well.save().columns.front().depth < .025, "less storage reduces the initial flow");
    }
    // Rain and melt enter the same aquifer. Freeze a shower, then thaw
    // the stored snow without any additional atmospheric input.
    {
        WaterState cold{.vapor = 8, .runoff = {0}, .reserves = {{}}};
        WeatherSettings climate{.cycle_seconds = 5,
                                .rain_start = 1,
                                .rain_duration = 1,
                                .rain_per_second = .001,
                                .temperature = -2,
                                .daily_amplitude = 0,
                                .lapse_rate = 0,
                                .infiltration = .001};
        Hydrology snow;
        snow.load(land, t, cold, {.time_scale = 0}, climate);
        snow.update(land, t, 1);
        auto frozen = snow.save();
        check(snow.surface()->snowing(0) && frozen.reserves[0].groundwater == 0 &&
                  frozen.reserves[0].snow == 4.096,
              "snowfall stays frozen below zero");
        climate.temperature = 5;
        snow.load(land, t, frozen, {.time_scale = 0}, climate);
        snow.update(land, t, 1);
        auto const thaw = snow.save();
        double const melt = 5 * .004 * 4096 / 86400.;
        check(std::abs(thaw.reserves[0].groundwater - melt) < 1e-10 &&
                  std::abs(thaw.reserves[0].snow + melt - 4.096) < 1e-10 &&
                  thaw.vapor == frozen.vapor,
              "only melted snow recharges the aquifer");
        snow.load(land, t, cold, {.time_scale = 0}, climate);
        snow.update(land, t, 1);
        check(!snow.surface()->snowing(0) && snow.save().reserves[0].groundwater == 4.096,
              "a warm shower recharges groundwater directly");
    }
    auto const charged = h.save();
    state.reserves.front().groundwater = 0;
    h.load(land, t, state);
    h.update(land, t, 1);
    check(h.surface()->springs.empty() && h.save().reserves.front().groundwater == 0,
          "an exhausted spring stops");
    h.update(land, t, 21);
    check(h.surface()->raining && !h.surface()->springs.empty(),
          "rain recharges a depleted source");
    // Backfill a wet vent, independent of how much the last shower recharged.
    h.load(land, t, charged);
    t.edit(land, {{0, -1.25F, -6}, {0, 0, -6}, 1.5F, 10, TerrainMaterial::Rock});
    h.reshape(land, t);
    h.update(land, t, .5F);
    check(!h.surface()->damp.empty(), "water displaced by fill leaves a damp bank");
    check(h.surface()->springs.empty(),
          "backfill seals the vent instead of lifting it onto the dam");
}

void mountain_stream()
{
    // An empty channel proves the water travelled all the way from the spring.
    Continent land{ContinentData{.origin = {-32, -32},
                                 .tile_size = 16,
                                 .tiles = std::vector(4, std::vector<TileData>(4)),
                                 .spawn = {22, 0, 22},
                                 .patches = {},
                                 .blocks = {},
                                 .locations = {},
                                 .roads = {},
                                 .hills = {{{0, 0}, 12, 8, glm::vec2{-1, 0}, 2}},
                                 .rivers = {{{0, 0}, {4, 0}, 1.6F, 1.4F, 0.06F, {8, 6}},
                                            {{4, 0}, {9, 0}, 1.6F, 1.4F, 0, {6, 1}},
                                            {{9, 0}, {12, 0}, 1.6F, 1.4F, 0, {1, 0}},
                                            {{12, 0}, {16, 0}, 1.6F, 1.4F}}}};
    Terrain terrain;
    check(Terrain::relief(land, {0, 0}) > 6 && Terrain::relief(land, {12, 0}) < 0,
          "a high spring cuts a shallow bed into the summit");
    WorldCollision collision{land};
    auto const crossing = collision.terrain_below({4, 9, 0}, 10, 0);
    check(crossing && std::abs(crossing->height - Terrain::relief(land, {4, 0})) < .01F,
          "the physical stream bed follows the sloping channel");
    Hydrology h;
    WaterState initial{.vapor = 0, .runoff = {0.0}, .reserves = {{.groundwater = 4096}}};
    h.load(land, terrain, initial);
    h.update(land, terrain, 1);
    auto const start = h.surface();
    check(start->springs.size() == 1 && start->springs[0].y > 6 &&
              std::ranges::all_of(start->columns, [](auto c) { return c.y > 0; }),
          "only the elevated vent supplies an empty stream");
    Hydrology stepped;
    stepped.load(land, terrain, h.save());
    h.update(land, terrain, 79);
    for (int i = 0; i < 316; ++i)
        stepped.update(land, terrain, 0.25F);
    check(stepped.save().columns == h.save().columns &&
              stepped.surface()->rapids == h.surface()->rapids,
          "publishing intermediate water surfaces preserves downhill flow and rapids");
    check(std::ranges::any_of(h.surface()->columns,
                              [](auto c) { return c.x >= 48 && c.y < 0 && c.depth > .005F; }),
          "water reaches the lowland reach without prefilling downstream");
    check(!h.surface()->rapids.empty(), "downhill transfers create rapids");

    // A thin film can keep draining over a ledge during rain without evaporating.
    auto const &columns = h.surface()->columns;
    auto const ledge = std::ranges::find_if(columns, [&](auto const &c) {
        return terrain.sample(land, {c.x + 1, c.y - 1, c.z}).density >= 0;
    });
    check(ledge != columns.end(), "stream has a downhill face");
    WaterState film{.runoff = {0.0}, .columns = {{ledge->x, ledge->y, ledge->z, 1e-40F}}};
    h.load(land, terrain, film, {}, {.surface_evaporation = 0});
    h.update(land, terrain, .25F);
    check(h.surface()->columns.size() > 1 &&
              std::ranges::all_of(h.surface()->velocity,
                                  [](auto v) { return std::isfinite(v.x) && std::isfinite(v.y); }),
          "draining a nearly dry ledge keeps upstream and downstream velocities finite");
}

void divert_river()
{
    Continent land{ContinentData{.origin = {-32, -32},
                                 .tile_size = 16,
                                 .tiles = std::vector(4, std::vector<TileData>(4)),
                                 .spawn = {10, 0, 10},
                                 .patches = {},
                                 .blocks = {},
                                 .locations = {},
                                 .roads = {},
                                 .rivers = {{{0, -6}, {0, 6}, 1.75F, 1.25F}},
                                 .seed = 42}};
    Terrain t;
    Hydrology h;
    h.load(land, t, {});
    check(h.surface()->depth_at({0, -1, -3}) > 0, "river starts wet");
    t.edit(land, {{-2, -.5F, 0}, {2, -.5F, 0}, 1.F, 10, TerrainMaterial::Rock});
    t.edit(land, {{0, -1, -3}, {5, -1, -3}, 1.1F, 10});
    h.reshape(land, t);
    h.update(land, t, 9);
    check(h.surface()->depth_at({4, -2.F, -3}) > 0, "river reaches the new lower outlet");
    check(h.surface()->depth_at({0, -.5F, 0}) == 0, "a filled dam displaces water");
    t.edit(land, {{2, -1, -5}, {2, -1, -1}, 1.5F, 10, TerrainMaterial::Rock});
    h.reshape(land, t);
    Hydrology reloaded;
    reloaded.load(land, t, h.save());
    h.update(land, t, 5);
    reloaded.update(land, t, 5);
    check(h.save().columns == reloaded.save().columns &&
              h.surface()->velocity == reloaded.surface()->velocity,
          "edited banks produce the same flow as rebuilding from the saved water");
    check(h.surface()->depth_at({4, -2.F, -3}) > 0, "sealing a branch leaves standing water");
}

void regional_flow()
{
    auto const land = channel();
    Hydrology h;
    h.load(land, {}, {});
    auto const start = h.surface();
    h.update(land, {}, .25F);
    auto const state = h.save();
    check(state.regional_depths[0] < 2 && state.regional_depths[1] > 1 &&
              std::abs(state.regional_depths[0] + state.regional_depths[1] - 3) < 1e-10,
          "water moves down the surface gradient without loss");
    check(start->depth_at(land, {-16, 0, 0}) == 2 && h.surface()->depth_at(land, {-16, 0, 0}) < 2 &&
              h.surface()->regional.front().x_cm_s > 0,
          "published depth and current follow flow without mutating the previous snapshot");
    Hydrology restored;
    restored.load(land, {}, state);
    restored.update(land, {}, 2);
    h.update(land, {}, 2);
    check(restored.save().regional_depths == h.save().regional_depths,
          "reloading continues the same water exchange");
    auto reversed = state;
    reversed.regional_depths = {0, 1};
    restored.load(land, {}, reversed);
    restored.update(land, {}, .25F);
    check(restored.save().regional_depths.front() > 0 &&
              restored.surface()->regional.back().x_cm_s < 0,
          "a dry reach refills from the opposite direction");
}

void regional_shallows()
{
    auto const land = channel();
    auto fraction = [&](double depth) {
        // Hold the head difference constant while reducing the depth.
        Hydrology h;
        h.load(land, {}, WaterState{.runoff = {0}, .regional_depths = {depth, depth - .05}},
               {.flow_rate = 1, .max_transfer_fraction = .5});
        h.update(land, {}, .25F);
        return (depth - h.save().regional_depths.front()) / depth;
    };
    auto const film = fraction(.05);
    check(film > 0 && film < fraction(.2),
          "shallower water loses a smaller share of its volume without a hard depth floor");
}

void regional_dam()
{
    auto const land = channel();
    Hydrology h;
    Terrain terrain;
    h.load(land, terrain, {});
    terrain.edit(land, {{-8, 1, -9}, {-8, 1, 9}, 1.5F, 10, TerrainMaterial::Rock});
    h.reshape(land, terrain);
    h.update(land, terrain, .5F);
    check(h.save().regional_depths == std::vector<double>{2, 1},
          "a filled cross section stops regional exchange");
    auto const dam = terrain;
    // Remove the dam down to the bed without cutting a new intake below it.
    terrain.edit(land, {{-11, 1.5F, 0}, {-5, 1.5F, 0}, 1.5F, 10});
    h.reshape(land, terrain, dam);
    h.update(land, terrain, .25F);
    check(h.save().regional_depths[1] > 1, "opening the dam restores downstream supply");
}

void regional_diversion()
{
    auto const land = channel(2, 2);
    Hydrology h;
    Terrain terrain;
    h.load(land, terrain, {}, {}, {.rain_per_second = 0, .surface_evaporation = 0});
    terrain.edit(land, {{0, 0, 6}, {0, 0, 19}, 1.25F, 10});
    h.reshape(land, terrain);
    // The front cannot cross more than one 0.25 m face per substep.
    h.update(land, terrain, 80);
    auto const saved = h.save();
    double const withdrawn = (4 - saved.regional_depths[0] - saved.regional_depths[1]) * 256;
    double volume = 0;
    for (auto const &c : saved.columns)
        volume += c.depth * Terrain::spacing * Terrain::spacing;
    check(withdrawn > 0 && std::abs(withdrawn - volume) < 1e-8,
          "a channel cut draws real volume from the lake");
    check(h.surface()->depth_at({0, -1.25F, 17}) > 0,
          "water reaches the tunnel outside the atlas lake");
    Hydrology restored;
    restored.load(land, terrain, saved, {}, {.rain_per_second = 0, .surface_evaporation = 0});
    h.update(land, terrain, 1);
    restored.update(land, terrain, 1);
    check(h.save().regional_depths == restored.save().regional_depths &&
              h.save().columns == restored.save().columns,
          "reloaded cuts conserve the same flow");
}

void shovel_riverbank()
{
    // The sloping shore is higher than the water level at the nearest
    // river node, but the interpolated water surface still covers it.
    auto const land = channel(2, 2);
    Terrain t;
    Hydrology h;
    h.load(land, t, {}, {}, {.rain_per_second = 0, .surface_evaporation = 0});
    glm::vec3 const eye{-8, 4.65F, 16.5F};
    auto dig = [&](float z) {
        glm::vec3 const target{-8, Terrain::relief(land, {-8, z}), z};
        auto const stroke = WorldCollision{land, {}, {}, &t}.shovel_stroke(
            eye, glm::normalize(target - eye) * 2.8F, false);
        check(stroke.has_value(), "the shovel reaches the bank from dry land");
        auto const previous = t;
        check(!t.edit(land, *stroke).empty(), "the shovel removes soil");
        h.reshape(land, t, previous);
        h.update(land, t, 2);
    };
    dig(16.75F);
    check(h.surface()->columns.empty(), "a scoop behind an intact bank remains dry");
    dig(16.25F);
    dig(15.75F);
    dig(15.25F);
    h.update(land, t, 4);
    auto const state = h.save();
    double volume = 0;
    for (auto const &column : state.columns)
        volume += column.depth * Terrain::spacing * Terrain::spacing;
    auto const withdrawn = (4 - state.regional_depths[0] - state.regional_depths[1]) *
                           land.tile_size() * land.tile_size();
    check(h.surface()->depth_at({-8, 2.75F, 16.5F}) > .005F,
          "river water reaches the dry side of a shovel trench");
    check(volume > 0 && std::abs(withdrawn - volume) < 1e-8,
          "the bank draws its water from the adjacent river nodes");
}

void shovel_river_edge()
{
    auto const land = channel(2, 2);
    Terrain t;
    Hydrology h;
    h.load(land, t, {}, {}, {.rain_per_second = 0, .surface_evaporation = 0});
    glm::vec3 const eye{-8, 4.65F, 17.5F};
    auto const stroke = WorldCollision{land, {}, {}, &t}.shovel_stroke(
        eye, glm::normalize(glm::vec3{-8, 3, 16.25F} - eye) * 2.8F, false);
    check(stroke && !t.edit(land, *stroke).empty(), "a shovel opens the last dry column");
    h.reshape(land, t);
    h.update(land, t, 3);
    check(h.surface()->depth_at({-8, 2.75F, 16}) > .005F,
          "an exposed side face draws water without excavating the submerged bed");
    auto const previous = t;
    auto const upstream = h.save().regional_depths;
    t.edit(land, {{-9, 3, 15.75F}, {-7, 3, 15.75F}, .18F, 1, TerrainMaterial::Soil});
    h.reshape(land, t, previous);
    h.update(land, t, 2);
    auto const sealed = h.save();
    check(std::abs(upstream[0] + upstream[1] - sealed.regional_depths[0] -
                   sealed.regional_depths[1]) < 1e-10 &&
              !sealed.columns.empty(),
          "backfilling the river side stops inflow without deleting the pool");
}

void regional_weather()
{
    auto const land = channel(1, 1);
    Hydrology h;
    h.load(land, {}, {}, {.time_scale = 0, .runoff_fraction = 1},
           {.rain_start = 1,
            .rain_duration = 1,
            .initial_vapor_depth = .01,
            .rain_per_second = .001,
            .land_evaporation = 0,
            .surface_evaporation = .00001,
            .temperature = 20,
            .daily_amplitude = 0,
            .lapse_rate = 0,
            .relative_humidity = .5});
    h.update(land, {}, 1);
    auto const wet = h.save();
    h.update(land, {}, 1);
    auto const dry = h.save();
    check(wet.regional_depths[0] > 1 && dry.regional_depths[0] < wet.regional_depths[0] &&
              std::abs((dry.regional_depths[0] + dry.regional_depths[1] - 2) * 256 + dry.vapor -
                       .01 * 4096) < 1e-8,
          "rainfall and evaporation exchange volume even while transport is paused");
}

void present_water()
{
    auto const land = Continent::make_present();
    Hydrology h;
    h.load(land, {}, {});
    auto const initial = h.surface();
    h.update(land, {}, 1);
    check(!initial->regional.empty() &&
              std::ranges::any_of(h.surface()->regional,
                                  [](auto r) { return r.x_cm_s || r.z_cm_s; }) &&
              !std::ranges::equal(h.surface()->regional, initial->regional, {},
                                  &RegionalWater::depth_mm, &RegionalWater::depth_mm),
          "the shipped continent publishes flowing inland water");
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.water = h.save();
    Save::write(slot.directory(), data);
    auto const saved = Save{slot.directory()};
    check(saved.water().regional_depths == data.session.water.value().regional_depths,
          "continental water levels survive the binary save");
}

void present_water_sync()
{
    auto settings = SimulationSettings::load("runtime/server");
    settings.world.time_scale = 1;
    settings.hydrology.time_scale = 1;
    settings.hydrology.tick_rate = 4;
    settings.hydrology.flow_rate = 1;
    settings.hydrology.max_transfer_fraction = .5;
    GameServer server{"runtime/server/saves/01", "runtime/server/dialogs/catalog.yaml",
                      "runtime/server", settings};
    GameClient client{server.endpoint(), "runtime/server", "runtime/server/dialogs/catalog.yaml"};
    auto const first = client.presentation_snapshot().water;
    check(first && first->regional.size() == client.continent().water_tiles().size(),
          "the initial client snapshot covers the whole river network");
    auto const next = wait_frame(client, [&](auto const &frame) {
        return frame.water &&
               !std::ranges::equal(frame.water->regional, first->regional, {},
                                   &RegionalWater::depth_mm, &RegionalWater::depth_mm);
    });
    check(std::ranges::any_of(next.water->regional, [](auto r) { return r.x_cm_s || r.z_cm_s; }),
          "the client receives current and level changes over TCP");
}

void foundation_failure()
{
    Continent land{ContinentData{
        .origin = {-32, -32},
        .tile_size = 16,
        .tiles = std::vector(4, std::vector<TileData>(4)),
        .spawn = {10, 0, 10},
        .patches = {},
        .blocks =
            {{{0, 0, 0}, {4, 2, 1}, ContinentSurface::Stone, true, false, BlockShape::Box, 1},
             {{0, 2, 0}, {4, 2.5F, 4}, ContinentSurface::Wood, true, true, BlockShape::Box, 1},
             {{5, 0, 0}, {6, 2, 1}, ContinentSurface::Stone, true, false, BlockShape::Box, 2}},
        .locations = {},
        .roads = {},
        .foundations = {{{{0, 0}, {4, 4}}, 0}, {{{5, 0}, {6, 1}}, 0}}}};
    Terrain t;
    t.edit(land, {{.5F, 0, .5F}, {.5F, -.5F, .5F}, .6F, 10});
    check(!t.collapsed(1), "a single missing corner does not destroy a house");
    WorldCollision before{land, {}, {}, &t};
    t.edit(land, {{2, 0, 2}, {2, -1, 2}, 2.1F, 10});
    WorldCollision after{land, {}, {}, &t};
    check(t.collapsed(1) && !t.collapsed(2), "collapse is local to an unsupported building");
    check(!before.can_stand({1, 0, .5F}, .2F, 1.8F) && after.can_stand({1, 0, .5F}, .2F, 1.8F),
          "wall is gone in the new snapshot");
    check(!after.ceiling_above({3, 1, 3}, 2, .2F) && !after.can_stand({5.5F, 0, .5F}, .2F, 1.8F),
          "roof disappears with its walls but adjacent buildings remain");
    t.edit(land, {{2, 0, 2}, {2, -1, 2}, 2.1F, 10, TerrainMaterial::Soil});
    check(t.collapsed(1), "backfill cannot resurrect the building");
}

void landscape_save()
{
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &f = world.continent().foundations().front();
    auto const center = (f.bounds.min + f.bounds.max) * .5F;
    auto const p = glm::vec3(center.x, f.bottom, center.y);
    float const radius = glm::length(f.bounds.max - f.bounds.min) * .48F;
    world.edit_terrain({p, p, radius, 10});
    check(world.terrain().collapsed(1), "excavated building falls");
    world.update(0.375F, {});
    auto const saved = world.snapshot();
    Save::write(slot.directory(), saved);
    GameWorld restored{Save{slot.directory()}, dialog_catalog, fixtures};
    check(restored.terrain().ruins() == world.terrain().ruins(),
          "collapsed buildings survive save");
    check(restored.water()->columns == world.water()->columns, "wet intervals survive save");
    check(restored.snapshot().session.water.value().reserves ==
              saved.session.water.value().reserves,
          "binary save preserves groundwater and snow");
    check(restored.snapshot().session.water.value().weather_seconds == .375,
          "binary save preserves fractional weather time");
    restored.update(.125F, {});
    world.update(.125F, {});
    check(restored.water()->columns == world.water()->columns,
          "fractional water clock survives save");
}

} // namespace tests
