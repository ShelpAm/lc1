#include "layout.hpp"

#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/village.hpp"

#include <algorithm>

#include <cmath>

namespace lc1 {

void finish_building(ContinentData &data, std::size_t first, Foundation foundation)
{
    data.foundations.push_back(foundation);
    for (auto &block : std::span{data.blocks}.subspan(first))
        block.building = static_cast<std::uint32_t>(data.foundations.size());
}

void add_starter_buildings(ContinentData &data, bool stairs)
{
    auto patch = [&](glm::vec2 min, glm::vec2 max, ContinentSurface surface) {
        data.patches.push_back({{min, max}, surface});
    };
    auto block = [&](glm::vec3 min, glm::vec3 max, ContinentSurface surface, bool solid = true,
                     bool walkable_top = false, BlockShape shape = BlockShape::Box) {
        data.blocks.push_back({min, max, surface, solid, walkable_top, shape});
    };

    auto first = data.blocks.size();
    // A square spiral stair tower southeast of the spawn/showcase clearing. The route
    // wraps around a central stone core; each of the four sides rises 2.4 m, so one
    // full loop adds 9.6 m. Two loops give ground, 9.6 m and 19.2 m levels at the
    // same XZ columns, with upper flights stacked above lower ones.
    if (stairs) {
        constexpr float stair_x = 28.0F;
        constexpr float stair_z = 58.0F;
        constexpr float step_rise = 0.3F;
        constexpr float step_tread = 0.5F;
        constexpr int steps_per_flight = 8;
        constexpr int flight_count = 8;
        constexpr int flights_per_loop = 4;
        constexpr float flight_height = step_rise * static_cast<float>(steps_per_flight);
        constexpr float loop_height = flight_height * static_cast<float>(flights_per_loop);
        constexpr float landing_size = 2.0F;
        constexpr float walkway_width = 2.0F;
        constexpr float slab_thickness = 0.2F;

        patch({stair_x - 1.0F, stair_z - 1.0F}, {stair_x + 9.0F, stair_z + 9.0F},
              ContinentSurface::Stone);

        // Central core: 4 x 4 m, rising through both loops. It is not walkable and
        // keeps the route a ring rather than allowing shortcuts through the middle.
        block({stair_x + walkway_width, 0.0F, stair_z + landing_size},
              {stair_x + 6.0F, loop_height * 2.0F, stair_z + 6.0F}, ContinentSurface::Stone, true,
              false);

        for (int flight = 0; flight < flight_count; ++flight) {
            int const loop = flight / flights_per_loop;
            int const side = flight % flights_per_loop;
            float const flight_base =
                static_cast<float>(loop) * loop_height + static_cast<float>(side) * flight_height;
            float const first_level_base = static_cast<float>(side) * flight_height;

            for (int step = 0; step < steps_per_flight; ++step) {
                float const top = flight_base + static_cast<float>(step + 1) * step_rise;
                float const bottom = loop == 0 && side == 0 ? 0.0F : top - slab_thickness;
                float const offset = static_cast<float>(step) * step_tread;
                if (side == 0) {
                    // West side, walking north.
                    float const z = stair_z + 6.0F - offset - step_tread;
                    block({stair_x, bottom, z}, {stair_x + walkway_width, top, z + step_tread},
                          ContinentSurface::Stone, true, true);
                }
                else if (side == 1) {
                    // North side, walking east.
                    float const x = stair_x + walkway_width + offset;
                    block({x, bottom, stair_z}, {x + step_tread, top, stair_z + walkway_width},
                          ContinentSurface::Stone, true, true);
                }
                else if (side == 2) {
                    // East side, walking south.
                    float const z = stair_z + walkway_width + offset;
                    block({stair_x + 6.0F, bottom, z},
                          {stair_x + 6.0F + walkway_width, top, z + step_tread},
                          ContinentSurface::Stone, true, true);
                }
                else {
                    // South side, walking west.
                    float const x = stair_x + 6.0F - offset - step_tread;
                    block({x, bottom, stair_z + 6.0F},
                          {x + step_tread, top, stair_z + 6.0F + walkway_width},
                          ContinentSurface::Stone, true, true);
                }
            }

            // Corner landing after this flight. Its height completes the side's rise.
            float const top =
                first_level_base + static_cast<float>(loop) * loop_height + flight_height;
            float const bottom = loop == 0 && side == 0 ? 0.0F : top - slab_thickness;
            if (side == 0) {
                block({stair_x, bottom, stair_z},
                      {stair_x + landing_size, top, stair_z + landing_size},
                      ContinentSurface::Stone, true, true);
            }
            else if (side == 1) {
                block({stair_x + 6.0F, bottom, stair_z},
                      {stair_x + 6.0F + landing_size, top, stair_z + landing_size},
                      ContinentSurface::Stone, true, true);
            }
            else if (side == 2) {
                block({stair_x + 6.0F, bottom, stair_z + 6.0F},
                      {stair_x + 6.0F + landing_size, top, stair_z + 6.0F + landing_size},
                      ContinentSurface::Stone, true, true);
            }
            else {
                block({stair_x, bottom, stair_z + 6.0F},
                      {stair_x + landing_size, top, stair_z + 6.0F + landing_size},
                      ContinentSurface::Stone, true, true);
            }
        }
        finish_building(data, first, {{{28, 58}, {36, 66}}, 0});
    }

    // The city district includes the farms outside its inner curtain wall.
    patch({-6, -66}, {6, 0}, ContinentSurface::Road);
    patch({-21, -91}, {24, -58}, ContinentSurface::Stone);
    patch({-9, -149}, {1, -89}, ContinentSurface::Road);
    patch({-35, -152}, {26, -133}, ContinentSurface::Stone);
    patch({-61, -44}, {-4, -39}, ContinentSurface::Road);
    patch({4, -37}, {60, -32}, ContinentSurface::Road);
    patch({-55, -81}, {-19, -75}, ContinentSurface::Road);
    patch({23, -72}, {52, -66}, ContinentSurface::Road);
    patch({-36, -134}, {-31, -18}, ContinentSurface::Road);
    patch({31, -121}, {36, -21}, ContinentSurface::Road);
    patch({-53, -123}, {50, -118}, ContinentSurface::Road);
    block({-72, 0, -4}, {-6, 8, 0}, ContinentSurface::Stone);
    block({6, 0, -4}, {72, 8, 0}, ContinentSurface::Stone);
    block({-6, 6, -4}, {6, 12, 0}, ContinentSurface::Stone);
    block({-72, 0, -184}, {54, 8, -180}, ContinentSurface::Stone);
    block({-72, 0, -180}, {-68, 8, -4}, ContinentSurface::Stone);
    block({68, 0, -98}, {72, 8, -4}, ContinentSurface::Stone);
    block({50, 0, -98}, {68, 8, -94}, ContinentSurface::Stone);
    block({50, 0, -180}, {54, 8, -98}, ContinentSurface::Stone);
    for (auto const p : {glm::vec2{-67, -5}, glm::vec2{67, -5}, glm::vec2{67, -93},
                         glm::vec2{49, -179}, glm::vec2{-67, -179}, glm::vec2{-67, -83}}) {
        block({p.x - 5, 0, p.y - 5}, {p.x + 5, 13, p.y + 5}, ContinentSurface::Stone, true, false,
              BlockShape::CylinderY);
        block({p.x - 5.4F, 12, p.y - 5.4F}, {p.x + 5.4F, 13.5F, p.y + 5.4F}, ContinentSurface::Wood,
              false, false, BlockShape::CylinderY);
        block({p.x - 5.6F, 13.5F, p.y - 5.6F}, {p.x + 5.6F, 19, p.y + 5.6F}, ContinentSurface::Roof,
              true, false, BlockShape::GableX);
    }
    for (float x : {-14.0F, 14.0F}) {
        first = data.blocks.size();
        block({x - 5.0F, 0.0F, -8.0F}, {x + 5.0F, 16.0F, 4.0F}, ContinentSurface::Stone);
        block({x - 6, 16, -9}, {x + 6, 22, 5}, ContinentSurface::Roof, true, false,
              BlockShape::GableZ);
        for (float y : {9.F, 15.5F})
            block({x - 5.4F, y, -8.4F}, {x + 5.4F, y + 0.45F, 4.4F}, ContinentSurface::Wood, false);
        for (float dx : {-3.F, 0.F, 3.F})
            block({x + dx - 0.48F, 11, 3.95F}, {x + dx + 0.48F, 14, 4.08F},
                  ContinentSurface::Window, false);
        for (float dx : {-4.6F, 4.6F})
            block({x + dx - 0.32F, 0, 3.9F}, {x + dx + 0.32F, 16, 4.3F}, ContinentSurface::Wood,
                  false);
        block({x - 1, 5, 4.02F}, {x + 1, 9, 4.15F}, ContinentSurface::Roof, false);
        finish_building(data, first, {{{x - 5, -8}, {x + 5, 4}}, 0, {"gatehouse", 16, 6}});
    }
    block({-9, 12, -5}, {9, 15, 1}, ContinentSurface::Roof, true, false, BlockShape::GableX);
    block({-6, 6, -4.25F}, {6, 6.6F, 0.25F}, ContinentSurface::Wood, false);
    for (float x : {-4.F, -2.F, 0.F, 2.F, 4.F})
        block({x - 0.55F, 8, -0.1F}, {x + 0.55F, 10.8F, 0.12F}, ContinentSurface::Window, false);
    for (float x = -60.F; x <= 60.F; x += 5.F) {
        if (std::abs(x) >= 22.0F)
            block({x - 1.2F, 8.F, -4.F}, {x + 1.2F, 9.5F, 0.F}, ContinentSurface::Stone);
    }

    // Frontages follow the two lanes, with gaps for cross streets and shared courts.
    struct Lot {
        float x, z, width, depth, eaves;
    };

    constexpr Lot lots[] = {
        {-23, -24, 15, 12, 7},   {-19, -37, 12, 11, 10}, {-27, -57, 17, 11, 6},
        {7, -29, 12, 16, 9},     {9, -48, 18, 9, 6},     {8, -59, 13, 9, 8},
        {-30, -72, 8, 12, 11},   {24, -64, 15, 11, 7},   {-29, -99, 16, 15, 8},
        {-27, -115, 13, 13, 6},  {5, -114, 18, 16, 10},  {23, -90, 17, 14, 6},
        {13, -96, 8, 11, 22},    {-61, -24, 18, 12, 5},  {-54, -37, 15, 10, 6},
        {-64, -66, 12, 19, 8},   {-49, -61, 10, 14, 5},  {-58, -104, 19, 16, 7},
        {-64, -116, 12, 10, 5},  {37, -27, 22, 13, 6},   {24, -28, 10, 12, 5},
        {41, -53, 19, 12, 9},    {47, -64, 15, 8, 5},    {46, -88, 15, 13, 7},
        {38, -115, 9, 14, 6},    {-59, -145, 18, 17, 8}, {-62, -174, 14, 24, 10},
        {-44, -172, 11, 16, 6},  {28, -145, 16, 19, 7},  {27, -172, 14, 23, 9},
        {-28, -173, 10, 20, 17}, {10, -173, 10, 20, 17}};
    for (auto const [x, z, w, d, h] : lots) {
        first = data.blocks.size();
        bool const tower = h > 15;
        block({x, 0, z}, {x + w, h, z + d},
              tower ? ContinentSurface::Stone : ContinentSurface::Plaster);
        block({x - 0.7F, h, z - 0.7F},
              {x + w + 0.7F, h + (tower ? 8.F : std::min(w, d) * 0.39F), z + d + 0.7F},
              ContinentSurface::Roof, true, false, w > d ? BlockShape::GableX : BlockShape::GableZ);
        block({x - 0.14F, 0, z - 0.14F}, {x + w + 0.14F, 0.6F, z + d + 0.14F},
              ContinentSurface::Stone, false);
        bool const shop = z >= -59 && x >= -27 && x < 14;
        float const side = x < 0 ? 1.F : -1.F;
        float const face = x < 0 ? x + w : x;
        float const middle = z + d * 0.5F;
        block({face - 0.18F, 0, middle - 0.85F}, {face + 0.18F, 2.8F, middle + 0.85F},
              ContinentSurface::Wood, false);
        for (float y = h - 0.22F; y > 2.8F; y -= 3.2F) {
            block({x - 0.2F, y, z - 0.2F}, {x + w + 0.2F, y + 0.18F, z + d + 0.2F},
                  ContinentSurface::Wood, false);
            for (float f : {0.22F, 0.78F}) {
                block({face - 0.1F, y - 2, z + d * f - 0.7F},
                      {face + 0.1F, y - 0.48F, z + d * f + 0.7F}, ContinentSurface::Window, false);
                block({x + w * f - 0.64F, y - 2, z + d - 0.1F},
                      {x + w * f + 0.64F, y - 0.48F, z + d + 0.1F}, ContinentSurface::Window,
                      false);
            }
        }
        for (float end : {z, z + d})
            block({face - 0.16F, 0, end - 0.15F}, {face + 0.16F, h, end + 0.15F},
                  ContinentSurface::Wood, false);
        if (shop) {
            float const edge = face + side * 2.3F;
            for (float end : {middle - 3, middle + 3})
                block({edge - 0.1F, 0, end - 0.1F}, {edge + 0.1F, 3.15F, end + 0.1F},
                      ContinentSurface::Wood);
            for (int stripe = 0; stripe < 9; ++stripe) {
                float const start = middle - 3.375F + stripe * 0.75F;
                block({std::min(face, edge) - 0.2F, 3.12F, start},
                      {std::max(face, edge) + 0.2F, 3.36F, start + 0.75F},
                      stripe % 2 ? ContinentSurface::Canvas : ContinentSurface::Roof, false);
            }
            block({edge - 0.42F, 0, middle + 1}, {edge + 0.42F, 0.94F, middle + 3},
                  ContinentSurface::Wood);
        }
        // Face the door towards the lane. The model's long axis follows the
        // same ridge as the conservative collision roof.
        auto const key = tower   ? "keep_tower"
                         : shop  ? (w > d ? "shop_end" : "shop")
                         : w > d ? (h >= 8 ? "town_end" : "gabled_home")
                                 : (h >= 8 ? "town" : "merchant");
        finish_building(data, first,
                        {{{x, z}, {x + w, z + d}},
                         0,
                         {key, h, tower ? 8.F : std::min(w, d) * .39F, x < 0 ? 1 : -1}});
    }
    // Recessed hall and the covered loggia between the two keep towers.
    first = data.blocks.size();
    block({-18, 0, -174}, {10, 12, -154}, ContinentSurface::Plaster);
    block({-19, 12, -175}, {11, 20, -153}, ContinentSurface::Roof, true, false, BlockShape::GableX);
    block({-7, 0, -154}, {-1, 6, -153.6F}, ContinentSurface::Wood, false);
    for (float x = -16; x <= 8; x += 4)
        block({x - 0.32F, 0, -151}, {x + 0.32F, 6, -150.36F}, ContinentSurface::Wood);
    block({-18, 6, -154}, {10, 8, -150}, ContinentSurface::Roof, true, false, BlockShape::GableX);
    finish_building(data, first, {{{-18, -174}, {10, -154}}, 0, {"guildhall", 12, 8}});
    // Two ranks of awnings leave the centre of the exchange open to foot traffic.
    for (auto const stall :
         {glm::vec2{-14, -64}, glm::vec2{-14, -71}, glm::vec2{14, -66}, glm::vec2{14, -73}}) {
        first = data.blocks.size();
        float const x = stall.x, z = stall.y;
        float const front = x + (x < 0 ? 1.3F : -1.3F);
        for (float side : {-1.F, 1.F})
            for (float end : {-1.F, 1.F})
                block({x + side * 1.4F - 0.08F, 0, z + end * 2 - 0.08F},
                      {x + side * 1.4F + 0.08F, 2.84F, z + end * 2 + 0.08F},
                      ContinentSurface::Wood);
        for (int stripe = 0; stripe < 7; ++stripe) {
            float const a = z - 2.45F + 0.7F * stripe;
            block({x - 1.86F, 2.8F, a}, {x + 1.86F, 3.48F, a + 0.7F},
                  stripe % 2 ? ContinentSurface::Canvas
                  : x < 0    ? ContinentSurface::Roof
                             : ContinentSurface::Foliage,
                  false, false, BlockShape::GableZ);
        }
        block({front - 0.42F, 0, z - 1.8F}, {front + 0.42F, 0.88F, z + 1.8F},
              ContinentSurface::Wood);
        for (int n = 0; n < 6; ++n) {
            float const a = z - 1.5F + n * 0.58F;
            block({front - 0.3F, 0.88F, a - 0.24F}, {front + 0.3F, 1.08F, a + 0.24F},
                  n % 3 == 0   ? ContinentSurface::Roof
                  : n % 3 == 1 ? ContinentSurface::Foliage
                               : ContinentSurface::Canvas,
                  false, false, BlockShape::CylinderY);
        }
        finish_building(data, first,
                        {{{x - 1.5F, z - 2.1F}, {x + 1.5F, z + 2.1F}},
                         0,
                         {"market", 2.8F, .68F, x < 0 ? 1 : -1}});
    }
    // Grain strips and headlands behind the walls.
    for (auto const corner :
         {glm::vec2{-141, -130}, glm::vec2{89, -175}, glm::vec2{-56, -284}, glm::vec2{16, -324}}) {
        for (int i = 0; i < 6; ++i) {
            auto const bed = corner + glm::vec2{i * 8, 0};
            patch(bed, bed + glm::vec2{7, 62},
                  i % 3 == 0 ? ContinentSurface::Road : ContinentSurface::Canvas);
        }
    }
    // Southfield: the main through-road stays open; offset yards and narrow spurs
    // reveal the workshop, market and distant bell tower in successive views.
    auto house = [&](float x, float z, float width, float depth, float eaves,
                     bool ridge_x = false) {
        auto const start = data.blocks.size();
        block({x, 0, z}, {x + width, 0.65F, z + depth}, ContinentSurface::Stone);
        block({x + 0.15F, 0.65F, z + 0.15F}, {x + width - 0.15F, eaves, z + depth - 0.15F},
              ContinentSurface::Plaster);
        data.blocks.push_back(
            {{x - 0.55F, eaves, z - 0.6F},
             {x + width + 0.55F, eaves + (ridge_x ? depth : width) * 0.65F, z + depth + 0.6F},
             ContinentSurface::Roof,
             true,
             false,
             ridge_x ? BlockShape::GableX : BlockShape::GableZ});
        // Timber bays wrap all four elevations, with a sill and an upper tie beam.
        for (float dx : {0.0F, width * 0.5F, width - 0.22F}) {
            for (float dz : {0.0F, depth - 0.22F})
                block({x + dx, 0.65F, z + dz}, {x + dx + 0.22F, eaves, z + dz + 0.22F},
                      ContinentSurface::Wood, false);
        }
        for (float y : {0.8F, eaves - 0.25F}) {
            block({x, y, z}, {x + width, y + 0.2F, z + 0.18F}, ContinentSurface::Wood, false);
            block({x, y, z + depth - 0.18F}, {x + width, y + 0.2F, z + depth},
                  ContinentSurface::Wood, false);
            block({x, y, z}, {x + 0.18F, y + 0.2F, z + depth}, ContinentSurface::Wood, false);
            block({x + width - 0.18F, y, z}, {x + width, y + 0.2F, z + depth},
                  ContinentSurface::Wood, false);
        }
        block({x + width * 0.5F - 0.65F, 0.65F, z - 0.03F},
              {x + width * 0.5F + 0.65F, 2.9F, z + 0.04F}, ContinentSurface::Wood, false);
        for (float dx : {width * 0.23F, width * 0.77F}) {
            block({x + dx - 0.4F, 2.0F, z - 0.06F}, {x + dx + 0.4F, 3.0F, z + 0.01F},
                  ContinentSurface::Window, false);
            block({x + dx - 0.52F, 1.85F, z - 0.18F}, {x + dx + 0.52F, 2.0F, z + 0.1F},
                  ContinentSurface::Wood, false);
        }
        // The long elevations face the lane. Give them real timber bays and
        // recessed-looking shuttered windows, rather than blank plaster walls.
        for (bool east : {false, true}) {
            float const face = east ? x + width - 0.15F : x + 0.15F;
            for (float fraction : {0.0F, 0.33F, 0.67F, 1.0F}) {
                float const z0 = z + 0.15F + (depth - 0.5F) * fraction;
                block({face - 0.13F, 0.65F, z0}, {face + 0.13F, eaves, z0 + 0.2F},
                      ContinentSurface::Wood, false);
            }
            for (float fraction : {0.23F, 0.77F}) {
                float const z0 = z + depth * fraction;
                block({face - 0.18F, 1.8F, z0 - 0.5F}, {face + 0.18F, 2.9F, z0 + 0.5F},
                      ContinentSurface::Window, false);
                for (float offset : {-0.68F, 0.5F})
                    block({face - 0.22F, 1.75F, z0 + offset},
                          {face + 0.22F, 3.0F, z0 + offset + 0.18F}, ContinentSurface::Wood, false);
                block({face - 0.25F, 1.65F, z0 - 0.72F}, {face + 0.25F, 1.8F, z0 + 0.72F},
                      ContinentSurface::Wood, false);
                if (eaves > 5) {
                    block({face - 0.18F, 4.0F, z0 - 0.4F}, {face + 0.18F, 4.9F, z0 + 0.4F},
                          ContinentSurface::Window, false);
                }
            }
            if (eaves > 5)
                block({face - 0.18F, 3.45F, z}, {face + 0.18F, 3.65F, z + depth},
                      ContinentSurface::Wood, false);
        }
        float const door_x = x < 0 ? x + width - 0.05F : x + 0.05F;
        float const door_z = z + depth * 0.5F;
        block({door_x - 0.15F, 0.65F, door_z - 0.7F}, {door_x + 0.15F, 2.8F, door_z + 0.7F},
              ContinentSurface::Wood, false);
        block({door_x - 0.18F, 2.75F, door_z - 0.9F}, {door_x + 0.18F, 3.05F, door_z + 0.9F},
              ContinentSurface::Wood, false);
        // Split the foundation into exposed stone courses, with staggered joints.
        for (int course = 0; course < 2; ++course) {
            float const y = static_cast<float>(course) * 0.3F;
            for (float offset = 0.15F; offset < depth - 0.5F; offset += 1.4F) {
                float const z0 = z + offset + static_cast<float>(course) * 0.25F;
                for (float side : {x - 0.06F, x + width - 0.06F})
                    block({side, y, z0}, {side + 0.12F, y + 0.26F, z0 + 1.1F},
                          ContinentSurface::Stone, false);
            }
        }
        block(
            {x + width - 2.0F, eaves - 0.5F, z + depth - 2.8F},
            {x + width - 0.8F, eaves + (ridge_x ? depth : width) * 0.65F + 1.2F, z + depth - 1.6F},
            ContinentSurface::Stone);
        auto const key = ridge_x     ? "cottage_end"
                         : eaves > 6 ? "inn"
                         : eaves > 5 ? "town"
                                     : "cottage";
        finish_building(data, start,
                        {{{x, z}, {x + width, z + depth}},
                         0,
                         {key, eaves, (ridge_x ? depth : width) * .65F, x < 0 ? 1 : -1}});
    };
    house(-17, 82, 10, 13, 5.3F);     // Tall gate-side dwelling.
    house(10, 91, 8, 10, 3.6F, true); // Lower cottage exposes the forge beyond it.
    house(-29, 119, 12, 9, 4.4F);     // Smith's home behind the working yard.
    // Southfield inn. Leave the hall and sleeping loft visible from above.
    first = data.blocks.size();
    block({26, 0, 136}, {35, 3.6F, 136.25F}, ContinentSurface::Plaster);
    block({34.75F, 0, 136}, {35, 3.6F, 151}, ContinentSurface::Plaster);
    block({26, 0, 150.75F}, {35, 3.6F, 151}, ContinentSurface::Plaster);
    for (auto [a, b] : {std::pair{136.F, 142.F}, std::pair{145.F, 151.F}}) {
        block({26, 0, a}, {26.25F, 2.8F, b}, ContinentSurface::Plaster);
        block({25.95F, 2.8F, a}, {26.3F, 3.1F, b}, ContinentSurface::Wood);
    }
    for (float x : {26.1F, 34.85F})
        for (float z : {136.2F, 142.F, 145.F, 150.8F})
            block({x - .15F, 0, z - .15F}, {x + .15F, 3.65F, z + .15F}, ContinentSurface::Wood);
    // Flagstones, a woven runner and timber-framed windows face the common room.
    patch({26, 136}, {35, 151}, ContinentSurface::Stone);
    block({26.2F, 0, 142.45F}, {30.7F, .012F, 144.55F}, ContinentSurface::Roof, false);
    for (float z : {142.6F, 144.3F})
        block({26.25F, .012F, z}, {30.65F, .018F, z + .08F}, ContinentSurface::Canvas, false);
    for (float z : {143.5F, 148.F}) {
        block({34.67F, 1, z - .9F}, {34.76F, 2.6F, z + .9F}, ContinentSurface::Window, false);
        for (float offset : {-.92F, 0.F, .92F})
            block({34.6F, .92F, z + offset - .05F}, {34.75F, 2.7F, z + offset + .05F},
                  ContinentSurface::Wood, false);
        for (float y : {.94F, 1.92F, 2.6F})
            block({34.58F, y, z - 1}, {34.75F, y + .09F, z + 1}, ContinentSurface::Wood, false);
    }
    for (float y : {1.F, 1.85F}) {
        block({27, y, 150.2F}, {31, y + .09F, 150.75F}, ContinentSurface::Wood, false);
        for (int i = 0; i < 6; ++i) {
            float x = 27.25F + i * .52F;
            block({x, y + .09F, 150.28F}, {x + .24F, y + .48F, 150.54F},
                  i % 2 ? ContinentSurface::Foliage : ContinentSurface::Roof, false, false,
                  BlockShape::CylinderY);
        }
    }
    // Climb east to the landing, then turn south onto the loft.
    for (int i = 0; i < 10; ++i) {
        float x = 27.5F + .5F * i;
        block({x, 0, 136.5F}, {x + .5F, .3F * (i + 1), 138.5F}, ContinentSurface::Wood, true, true);
    }
    block({32.5F, 2.8F, 136.25F}, {34.75F, 3, 138.5F}, ContinentSurface::Wood, true, true);
    block({26.25F, 2.8F, 138.5F}, {34.75F, 3, 141.5F}, ContinentSurface::Wood, true, true);
    block({26.3F, 3, 141.3F}, {34.7F, 3.75F, 141.5F}, ContinentSurface::Wood);
    block({27, 3, 139}, {29.2F, 3.4F, 140.25F}, ContinentSurface::Wood);
    block({27, 3.4F, 139}, {29.2F, 3.58F, 140.25F}, ContinentSurface::Canvas);
    block({27.1F, 3.58F, 139.1F}, {27.55F, 3.76F, 140.15F}, ContinentSurface::Canvas);
    block({28, 3.58F, 139}, {29.2F, 3.62F, 140.25F}, ContinentSurface::Roof, false);
    for (float x : {26.5F, 30.5F, 34.5F})
        block({x - .1F, 0, 141.1F}, {x + .1F, 2.8F, 141.3F}, ContinentSurface::Wood);
    block({27.5F, 0, 146.4F}, {31, 1, 147}, ContinentSurface::Wood);
    block({27.42F, 1, 146.32F}, {31.08F, 1.1F, 147.08F}, ContinentSurface::Canvas, false);
    for (float z : {144.F, 148.6F}) {
        for (float x : {31.95F, 33.F}) {
            block({x - .21F, .83F, z - .21F}, {x + .21F, .88F, z + .21F}, ContinentSurface::Plaster,
                  false, false, BlockShape::CylinderY);
            block({x + .2F, .83F, z + .06F}, {x + .36F, 1.07F, z + .22F}, ContinentSurface::Roof,
                  false, false, BlockShape::CylinderY);
        }
        block({32.3F, 0, z - .15F}, {32.7F, .72F, z + .15F}, ContinentSurface::Wood);
        block({31.45F, .72F, z - .4F}, {33.55F, .83F, z + .4F}, ContinentSurface::Wood);
        for (float side : {-1.F, 1.F})
            block({31.6F, 0, z + side - .2F}, {33.4F, .46F, z + side + .2F},
                  ContinentSurface::Wood);
    }
    finish_building(data, first, {{{26, 136}, {35, 151}}, 0});
    house(-23, 153, 7, 9, 3.2F, true); // Small rear cottage, not a repeated housing row.

    first = data.blocks.size();
    // Open-front smithy: a masonry hearth, rear walls and a canopy over
    // the workbench. The yard opens east towards the lane, rather than facing a wall.
    block({-29, 0, 105}, {-26, 3.4F, 114}, ContinentSurface::Stone);
    block({-29, 0, 113}, {-16, 3.4F, 114}, ContinentSurface::Stone);
    for (float z : {105.0F, 113.5F})
        block({-16.5F, 0, z}, {-16, 3.4F, z + 0.5F}, ContinentSurface::Wood);
    data.blocks.push_back({{-30, 3.4F, 104},
                           {-15, 7.4F, 115},
                           ContinentSurface::Roof,
                           true,
                           false,
                           BlockShape::GableZ});
    // The hearth bed rests on masonry down to ground level, not on a floating slab.
    block(village::hearth + glm::vec3{-2.5F, -1.5F, -1.5F},
          village::hearth + glm::vec3{1, -0.5F, 1.5F}, ContinentSurface::Stone);
    block(village::hearth + glm::vec3{-2.5F, -0.5F, -1.5F},
          village::hearth + glm::vec3{1, -0.05F, 1.5F}, ContinentSurface::Stone);
    block(village::chimney + glm::vec3{-1, -6, -1}, village::chimney + glm::vec3{1, 0, 1},
          ContinentSurface::Stone);
    // Anvil: broad foot, narrow waist, overhanging striking face and horn.
    block({-20.4F, 0, 109}, {-19.2F, 0.75F, 110.2F}, ContinentSurface::Wood);
    block({-20.1F, 0.75F, 109.3F}, {-19.5F, 1.05F, 109.9F}, ContinentSurface::Stone);
    block({-20.5F, 1.05F, 109.1F}, {-18.9F, 1.25F, 110.1F}, ContinentSurface::Stone);
    block({-19, 1.08F, 109.35F}, {-18.4F, 1.2F, 109.85F}, ContinentSurface::Stone);
    block({-24, 0, 112}, {-20.5F, 1.05F, 112.8F}, ContinentSurface::Wood);
    for (int i = 0; i < 7; ++i) {
        float const offset = static_cast<float>(i) * 0.34F;
        block({-25 + offset, 0, 115.5F}, {-24.8F + offset, 0.3F, 117}, ContinentSurface::Stone,
              false);
    }

    finish_building(data, first, {{{-29, 105}, {-16, 114}}, 0, {"smithy", 3.4F, 4.F, 1}});
    // Household supplies stay against walls, leaving doorways and desire lines free.
    for (auto const base : {glm::vec2{-17, 97}, glm::vec2{19, 94}, glm::vec2{-23, 164}}) {
        for (int layer = 0; layer < 3; ++layer) {
            for (int log = 0; log < 4 - layer; ++log) {
                float const x = base.x + static_cast<float>(log) * 0.35F;
                float const y = static_cast<float>(layer) * 0.28F;
                block({x, y, base.y}, {x + 0.3F, y + 0.25F, base.y + 1.5F}, ContinentSurface::Wood,
                      false, false, BlockShape::CylinderZ);
            }
        }
        block({base.x + 2, 0, base.y}, {base.x + 2.6F, 0.7F, base.y + 0.6F}, ContinentSurface::Wood,
              true, false, BlockShape::CylinderY);
    }
    // Two unequal stalls form a loose market edge, rather than a regular grid.
    for (auto const base : {glm::vec2{14, 121}, glm::vec2{21, 128}}) {
        first = data.blocks.size();
        for (float dx : {0.0F, 4.0F})
            for (float dz : {0.0F, 2.6F})
                block({base.x + dx, 0, base.y + dz},
                      {base.x + dx + 0.12F, 2.7F, base.y + dz + 0.12F}, ContinentSurface::Wood);
        data.blocks.push_back({{base.x - 0.3F, 2.7F, base.y - 0.35F},
                               {base.x + 4.4F, 3.4F, base.y + 3.1F},
                               ContinentSurface::Canvas,
                               false,
                               false,
                               BlockShape::GableZ});
        block({base.x, 0.8F, base.y + 1.5F}, {base.x + 4, 1, base.y + 2.5F},
              ContinentSurface::Wood);
        for (float dx : {0.4F, 1.6F, 3.1F})
            block({base.x + dx, 1, base.y + 1.7F}, {base.x + dx + 0.6F, 1.5F, base.y + 2.3F},
                  ContinentSurface::Canvas, false);
        finish_building(data, first,
                        {{base, base + glm::vec2{4, 2.6F}}, 0, {"market", 2.7F, .7F, 2}});
    }
    // A handcart parked by the inn: bed, two wheels and long handles.
    block({23, 0.55F, 133}, {25, 0.8F, 135.5F}, ContinentSurface::Wood);
    for (float x : {22.8F, 24.9F}) {
        block({x, 0, 133.8F}, {x + 0.3F, 0.9F, 134.7F}, ContinentSurface::Wood, true, false,
              BlockShape::CylinderX);
        block({x, 0.7F, 131}, {x + 0.15F, 0.85F, 133.8F}, ContinentSurface::Wood, false);
    }
    // Slatted sides and two canvas bundles sit inside the cart footprint.
    for (float x : {23.F, 24.9F}) {
        for (float z : {133.F, 135.4F})
            block({x, .8F, z}, {x + .1F, 1.4F, z + .1F}, ContinentSurface::Wood, false);
        for (float y : {.87F, 1.15F})
            block({x, y, 133.1F}, {x + .1F, y + .16F, 135.4F}, ContinentSurface::Wood, false);
    }
    for (float z : {133.3F, 134.3F})
        block({23.2F, .8F, z}, {24.8F, 1.58F, z + .78F}, ContinentSurface::Canvas, false, false,
              BlockShape::CylinderX);
    // Kitchen gardens: individual low beds and stick fencing, never Road patches.
    for (int row = 0; row < 4; ++row) {
        float const z = 170 + static_cast<float>(row) * 2.6F;
        block({-33, 0, z}, {-22, 0.2F, z + 0.9F}, ContinentSurface::Road, false);
        for (int plant = 0; plant < 8; ++plant) {
            float const x = -32 + static_cast<float>(plant) * 1.3F;
            block({x, 0.2F, z + 0.1F}, {x + 0.5F, 0.5F, z + 0.7F}, ContinentSurface::Foliage,
                  false);
        }
    }
    // Short boundaries enclose working yards without fencing across the routes.
    auto fence = [&](glm::vec2 from, glm::vec2 to) {
        bool const along_x = from.y == to.y;
        float const length = glm::distance(from, to);
        int const bays = static_cast<int>(std::ceil(length / 2.2F));
        for (int i = 0; i <= bays; ++i) {
            auto const position = glm::mix(from, to, static_cast<float>(i) / bays);
            block({position.x - 0.09F, 0, position.y - 0.09F},
                  {position.x + 0.09F, 1.1F, position.y + 0.09F}, ContinentSurface::Wood);
        }
        for (float y : {0.35F, 0.85F}) {
            auto const min = glm::min(from, to);
            auto const max = glm::max(from, to);
            block({min.x - 0.05F, y, min.y - 0.05F},
                  {max.x + (along_x ? 0.05F : 0.08F), y + 0.12F, max.y + 0.08F},
                  ContinentSurface::Wood);
        }
    };
    fence({-23, 80}, {-23, 99});
    fence({-23, 99}, {-18, 99});
    fence({24, 88}, {24, 107});
    fence({18, 107}, {24, 107});
    fence({39, 134}, {39, 158});
    fence({27, 158}, {39, 158});
    fence({-35, 166}, {-35, 181});
    fence({-35, 181}, {-21, 181});

    auto barrel = [&](glm::vec2 position, float height) {
        float const radius = height * 0.34F;
        block({position.x - radius, 0, position.y - radius},
              {position.x + radius, height, position.y + radius}, ContinentSurface::Wood, true,
              false, BlockShape::CylinderY);
        for (float y : {height * 0.16F, height * 0.78F})
            block({position.x - radius - 0.025F, y, position.y - radius - 0.025F},
                  {position.x + radius + 0.025F, y + 0.08F, position.y + radius + 0.025F},
                  ContinentSurface::Stone, false, false, BlockShape::CylinderY);
    };
    barrel({-17.7F, 106.6F}, 1.1F); // Quenching water beside the anvil.
    barrel({19.7F, 123}, 1.2F);
    barrel({20.3F, 124.3F}, 0.85F);
    barrel({25, 140}, 1.25F);
    barrel({24.5F, 141.3F}, 1.0F);

    first = data.blocks.size();
    // Split firewood under a low rain shelter beside the smith's home.
    for (float x : {-32.0F, -29.7F})
        for (float z : {120.0F, 125.0F})
            block({x, 0, z}, {x + 0.15F, 2.0F, z + 0.15F}, ContinentSurface::Wood);
    block({-32.4F, 2, 119.6F}, {-29.2F, 2.25F, 125.5F}, ContinentSurface::Roof);
    for (int row = 0; row < 3; ++row)
        for (int log = 0; log < 6 - row; ++log) {
            float const z = 120.2F + static_cast<float>(log) * 0.55F;
            float const y = static_cast<float>(row) * 0.4F;
            block({-32, y, z}, {-30, y + 0.38F, z + 0.5F}, ContinentSurface::Wood, false, false,
                  BlockShape::CylinderX);
        }
    finish_building(data, first, {{{-32, 120}, {-29.7F, 125}}, 0});
    // A trestle carries worked bars; rough stock stays against the back wall.
    for (float x : {-23.5F, -21.0F})
        block({x, 0, 111.9F}, {x + 0.25F, 1, 112.8F}, ContinentSurface::Wood);
    for (int bar = 0; bar < 5; ++bar) {
        float const z = 112.0F + static_cast<float>(bar) * 0.14F;
        block({-23.8F, 1.06F, z}, {-21.4F, 1.13F, z + 0.07F}, ContinentSurface::Stone, false);
    }
    first = data.blocks.size();
    // A stone well marks the market edge, with a cap, winding drum and bucket.
    block({17, 0, 116}, {19.8F, 0.3F, 118.8F}, ContinentSurface::Stone);
    for (float x : {17.2F, 19.2F}) {
        block({x, 0.3F, 116.3F}, {x + 0.35F, 1.1F, 118.5F}, ContinentSurface::Stone);
        block({x, 1.1F, 117.2F}, {x + 0.2F, 3.1F, 117.4F}, ContinentSurface::Wood);
    }
    for (float z : {116.3F, 118.15F})
        block({17.5F, 0.3F, z}, {19.2F, 1.1F, z + 0.35F}, ContinentSurface::Stone);
    block({17.4F, 2, 117}, {19.5F, 2.35F, 117.6F}, ContinentSurface::Wood, false, false,
          BlockShape::CylinderX);
    block({18.35F, 0.5F, 117.3F}, {18.4F, 2.1F, 117.35F}, ContinentSurface::Wood, false);
    data.blocks.push_back({{16.8F, 3.1F, 116},
                           {20, 4.2F, 119},
                           ContinentSurface::Roof,
                           true,
                           false,
                           BlockShape::GableX});
    block({20.2F, 0, 117.8F}, {20.8F, 0.65F, 118.4F}, ContinentSurface::Wood, true, false,
          BlockShape::CylinderY);

    finish_building(data, first, {{{17, 116}, {19.8F, 118.8F}}, 0, {"well", 4.2F}});
    first = data.blocks.size();
    // Tall, narrow bell tower anchors the view beyond the workshop roofline.
    block({-17, 0, 184}, {-11, 15, 190}, ContinentSurface::Stone);
    for (float x : {-17.0F, -12.0F})
        for (float z : {184.0F, 189.0F})
            block({x, 15, z}, {x + 1, 19, z + 1}, ContinentSurface::Stone);
    block({-17, 19, 184}, {-11, 19.5F, 190}, ContinentSurface::Wood);
    data.blocks.push_back({{-18, 19.5F, 183},
                           {-10, 25, 191},
                           ContinentSurface::Roof,
                           true,
                           false,
                           BlockShape::GableZ});
    block({-14.3F, 16, 186.7F}, {-13.7F, 17.5F, 187.3F}, ContinentSurface::Wood, false);

    finish_building(data, first, {{{-17, 184}, {-11, 190}}, 0, {"belfry", 19.5F, 5.5F, 1}});
    // These entrances also make local activity areas explicit in the existing road
    // graph; there is no second road-paint or collision representation.
    constexpr auto yard = village::smithy, market = village::market, tower = village::tower;
    auto const region = std::ranges::find(data.locations, LocationId{2}, &Location::id)->region;
    data.locations.push_back({yard,
                              "Smithy Yard",
                              LocationType::Wilderness,
                              region,
                              {{-30, 102}, {-8, 118}},
                              {-13, 110}});
    data.locations.push_back({market,
                              "Village Market",
                              LocationType::Wilderness,
                              region,
                              {{6, 117}, {26, 134}},
                              {10, 125}});
    data.locations.push_back({tower,
                              "Bell Tower",
                              LocationType::Wilderness,
                              region,
                              {{-20, 180}, {-7, 194}},
                              {-8, 183}});
    data.anchors.emplace("GrainStall", village::grain_stall);
    data.anchors.emplace("InnCounter", village::counter);
    data.anchors.emplace("Hearth", village::hearth);
    data.anchors.emplace("Chimney", village::chimney);
    auto const &tower_bounds = data.locations.back().bounds;
    auto const center = (tower_bounds.min + tower_bounds.max) * 0.5F;
    data.anchors.emplace("Tower", glm::vec3{center.x, 0, center.y});
    data.roads.push_back({RoadId{101},
                          "Smithy Approach",
                          LocationId{2},
                          yard,
                          5,
                          {{0, 112}, {-5, 115}, {-13, 110}}});
    data.roads.push_back(
        {RoadId{102}, "Market Lane", LocationId{2}, market, 3.2F, {{0, 112}, {5, 119}, {10, 125}}});
    data.roads.push_back({RoadId{103},
                          "Chapel Lane",
                          market,
                          tower,
                          2.4F,
                          {{10, 125}, {12, 145}, {6, 161}, {-8, 174}, {-8, 183}}});
}

void add_regional_settlements(ContinentData &data)
{
    using enum ContinentSurface;
    for (auto const &place : data.locations) {
        if (place.type == LocationType::City || place.type == LocationType::Wilderness)
            continue;
        if (place.id == LocationId{2})
            continue; // Southfield has its own smithy, inn and market.
        auto const region = std::ranges::find(data.regions, place.region, &Region::id)->type;
        bool const camp = place.type == LocationType::Camp;
        bool const port = place.type == LocationType::Port;
        bool const timber = region == RegionType::Forest || region == RegionType::Taiga;
        auto const origin = place.entrance;
        auto const offset = glm::vec3{origin.x, 0, origin.y};
        auto block = [&](glm::vec3 a, glm::vec3 b, ContinentSurface surface, bool solid = true,
                         BlockShape shape = BlockShape::Box) {
            data.blocks.push_back({a + offset, b + offset, surface, solid, false, shape});
        };
        auto patch = [&](glm::vec2 a, glm::vec2 b, ContinentSurface surface) {
            data.patches.push_back({{a + origin, b + origin}, surface});
        };
        auto dwelling = [&](float x, float z, float width, float length, float height,
                            std::string model = {}) {
            auto first = data.blocks.size();
            float const left = x - width / 2, right = x + width / 2;
            if (camp) {
                block({left, 0, z - length}, {right, height, z}, Canvas, true, BlockShape::GableZ);
                block({x - 0.7F, 0, z - 0.03F}, {x + 0.7F, 1.9F, z + 0.05F}, Wood, false);
                block({x - 0.08F, 0, z + 0.1F}, {x + 0.08F, height + 0.4F, z + 0.26F}, Wood);
            }
            else {
                block({left, 0, z - length}, {right, 0.6F, z}, Stone);
                block({left, 0.6F, z - length}, {right, height, z}, timber ? Wood : Plaster);
                block({left - 0.5F, height, z - length - 0.6F},
                      {right + 0.5F, height + width * (timber ? 0.64F : 0.4F), z + 0.6F}, Roof,
                      true, port ? BlockShape::GableX : BlockShape::GableZ);
                block({x - 0.7F, 0, z}, {x + 0.7F, 2.35F, z + 0.12F}, timber ? Stone : Wood, false);
                for (float side : {-1.F, 1.F}) {
                    float const window = x + side * width * 0.31F;
                    block({window - 0.58F, 1.3F, z}, {window + 0.58F, 2.46F, z + 0.1F}, Window,
                          false);
                    block({window - 0.76F, 1.18F, z}, {window + 0.76F, 1.31F, z + 0.28F}, Wood,
                          false);
                }
                block({left + 1, height - 0.3F, z - length + 1},
                      {left + 2, height + width * 0.48F + 1, z - length + 2}, Stone);
            }
            auto const key = camp              ? "tent"
                             : timber          ? "woodcutter"
                             : port            ? (width > 10 ? "warehouse" : "harbour")
                             : height > 5      ? "town_end"
                             : width >= length ? "homestead"
                                               : "gabled_home";
            finish_building(data, first,
                            {{origin + glm::vec2{left, z - length}, origin + glm::vec2{right, z}},
                             0,
                             {model.empty() ? key : std::move(model), height,
                              camp ? 0.F : width * (timber ? .64F : .4F)}});
        };
        // Small roadside lots face an open forecourt. Their entrance is off the carriageway.
        switch (place.type) {
        case LocationType::Station:
            dwelling(-2, -2, 10, 7, 4, "inn");
            for (float x : {4.F, 7.F})
                block({x, 0, 2}, {x + .3F, 1.4F, 2.3F}, Wood);
            block({4, 1.1F, 2}, {7, 1.35F, 2.3F}, Wood);
            continue;
        case LocationType::Farm:
        case LocationType::Mill:
            if (place.type == LocationType::Mill)
                dwelling(-3, -2, 9, 7, 7, "mill");
            else
                dwelling(-3, -2, 9, 7, 3, "cottage");
            for (int i = 0; i < 5; ++i) {
                float const z = 2.F + i * 1.4F;
                block({-8, 0, z}, {7, .55F, z + .8F}, i % 2 ? Foliage : Canvas, false);
            }
            continue;
        case LocationType::Pasture:
            dwelling(-4, -2, 8, 6, 3.8F, "homestead");
            for (float z : {2.F, 8.F}) {
                for (float x : {-8.F, -4.F, 0.F, 4.F, 8.F})
                    block({x, 0, z}, {x + .2F, 1.25F, z + .2F}, Wood);
                for (float y : {.4F, .95F})
                    block({-8, y, z}, {8, y + .16F, z + .16F}, Wood);
            }
            continue;
        case LocationType::Watchtower:
            dwelling(0, -2, 6, 6, 10, "watchtower");
            continue;
        case LocationType::Ruins:
            block({-8, 0, -7}, {5, 1.7F, -6}, Stone);
            block({-8, 0, -6}, {-7, 3.2F, 1}, Stone);
            for (float x : {-6.F, 5.F})
                block({x, 0, 4}, {x + 1, x < 0 ? 4.F : 2.F, 5}, Stone, true, BlockShape::CylinderY);
            continue;
        case LocationType::Quarry:
            for (int row = 0; row < 3; ++row)
                for (int i = 0; i < 5 - row; ++i) {
                    float const x = -8.F + 3.F * i;
                    block({x, 0, -8.F + row * 2}, {x + 2.8F, 4.5F - row * 1.5F, -6.F + row * 2},
                          Stone);
                }
            continue;
        case LocationType::Fishery:
            for (float z : {-4.F, 4.F}) {
                for (float x : {-6.F, 0.F, 6.F})
                    block({x, 0, z}, {x + .2F, 2.2F, z + .2F}, Wood);
                for (int i = 0; i < 3; ++i)
                    block({-6, .6F + i * .5F, z}, {6, .83F + i * .5F, z + .1F}, Canvas, false);
            }
            continue;
        default:
            break;
        }
        // Keep both axes clear for through traffic and the four market approaches.
        patch({-3, -13}, {3, port ? 33.F : 21.F}, Road);
        patch({-16, -3}, {17, 5}, Road);
        patch({-9, -10}, {9, -6}, Road);
        if (place.type == LocationType::Town) {
            patch({-45, -3}, {45, 3}, Road);
            patch({-3, -45}, {3, 45}, Road);
            patch({-15, -9}, {15, 6}, Stone);
            for (float side : {-1.F, 1.F}) {
                float const x = side * 32;
                dwelling(x, -10, 12, 11, 6, side < 0 ? "merchant" : "shop");
                dwelling(x, 21, 12, 11, 5, side < 0 ? "inn" : "smithy");
                dwelling(x, -32, 16, 10, 8, side < 0 ? "guildhall" : "town");
                dwelling(x, 42, 16, 10, 6, "warehouse");
                dwelling(side * 13, -32, 11, 10, 5, "town_end");
                dwelling(side * 13, 42, 11, 10, 5, "gabled_home");
                patch({-40, side * 26 - 2}, {40, side * 26 + 2}, Road);
            }
        }
        if (port) {
            dwelling(-10, -11, 13, 8, 5.5F);
            dwelling(9, -10, 9, 11, 4);
            dwelling(19, -5, 7, 9, 3.2F);
            dwelling(-18, 16, 8, 12, 4);
            for (float z : {10.F, 16.F, 22.F}) {
                for (float x : {-9.F, -5.F})
                    block({x, 0, z}, {x + 0.14F, 2.4F, z + 0.14F}, Wood);
                for (int row = 0; row < 4; ++row)
                    block({-9, 0.65F + row * 0.42F, z}, {-5, 0.73F + row * 0.42F, z + 0.12F},
                          Canvas, false);
            }
        }
        else if (camp) {
            dwelling(-9, -11, 7, 8, 3.8F);
            dwelling(8, -12, 9, 8, 4.6F);
            dwelling(18, -4, 6, 7, 3);
            if (region == RegionType::Wasteland) {
                dwelling(-19, 4, 6, 8, 3.1F);
                for (float z : {-3.F, 0.F, 3.F})
                    for (float x : {18.F, 19.3F, 20.6F})
                        block({x, 0, z}, {x + 1, 1.2F, z + 1}, Wood, true, BlockShape::CylinderY);
            }
            else {
                for (float z : {14.F, 15.F, 16.F})
                    block({-20, 0, z}, {-8, 1, z + 0.75F}, Wood, true, BlockShape::CylinderX);
            }
        }
        else if (timber) {
            dwelling(-9, -10, 9, 11, 4);
            dwelling(7, -13, 8, 7, 4.7F);
            dwelling(-19, 4, 7, 12, 3.3F);
            for (float x : {17.F, 21.F})
                block({x, 0, -7}, {x + 0.3F, 7, -6.7F}, Wood);
            block({16, 6, -9}, {22, 6.6F, -5}, Wood);
            block({15, 8, -10}, {23, 12, -4}, Roof, true, BlockShape::GableX);
            for (float x : {17.F, 21.F})
                block({x, 6.6F, -7}, {x + 0.3F, 8, -6.7F}, Wood);
        }
        else if (region == RegionType::Highlands) {
            dwelling(-9, -11, 12, 9, 6.3F);
            dwelling(9, -12, 10, 8, 5);
            for (float side : {-1.F, 1.F}) {
                float const x = side * 20.F;
                block({x - 3, 0, -19}, {x + 3, 12, -13}, Stone, true, BlockShape::CylinderY);
                block({x - 3.5F, 12, -19.5F}, {x + 3.5F, 15, -12.5F}, Roof, true,
                      BlockShape::GableX);
                block({x - 0.8F, 0, -13}, {x + 0.8F, 4, 4}, Stone);
            }
            block({-20, 0, -23}, {20, 4, -21}, Stone);
        }
        else {
            dwelling(-8, -10, 10, 8, 4.2F);
            dwelling(8, -10, 8, 7, 5.1F);
            dwelling(-18, -1, 7, 10, 3.4F);
            for (float x : {17.F, 21.F}) {
                block({x - 1.8F, 0, -16}, {x + 1.8F, 7, -12}, Wood, true, BlockShape::CylinderY);
                block({x - 2, 7, -16}, {x + 2, 8.8F, -12}, Roof, true, BlockShape::GableX);
            }
        }
        // Open workshop. Posts and counter lie outside the residents' paths.
        auto first = data.blocks.size();
        for (float x : {10.F, 16.F})
            for (float z : {7.F, 12.F})
                block({x, 0, z}, {x + 0.25F, 3.4F, z + 0.25F}, Wood);
        block({9.6F, 3.4F, 6.6F}, {16.7F, 5.2F, 12.7F}, camp ? Canvas : Roof, true,
              BlockShape::GableX);
        block({11, 0, 7}, {15, 1, 8}, Wood);
        for (int i = 0; i < 5; ++i) {
            float const x = 11.1F + 0.78F * i;
            block({x, 1, 7.1F}, {x + 0.64F, 1.3F, 7.8F},
                  timber  ? Wood
                  : port  ? Window
                  : i % 2 ? Foliage
                          : Canvas,
                  false);
        }
        finish_building(data, first,
                        {{origin + glm::vec2{10, 7}, origin + glm::vec2{16, 12}},
                         0,
                         {camp ? "canopy" : "workshop", 3.4F, 1.8F, 2}});
        if (port) {
            for (int i = 0; i < 23; ++i) {
                float const z = 25.F + i * 0.84F;
                block({-2.8F, 0, z}, {2.8F, 0.15F, z + 0.82F}, Wood, false);
                if (i % 5 == 0)
                    for (float x : {-2.75F, 2.5F})
                        block({x, -1, z}, {x + 0.25F, 1, z + 0.25F}, Wood);
            }
            for (float x : {-9.F, 8.F}) {
                block({x, 0, 30}, {x + 1.6F, 0.62F, 35}, Wood);
                block({x + 0.7F, 0.62F, 32}, {x + 0.84F, 5, 32.16F}, Wood);
                block({x + 0.84F, 1.7F, 32}, {x + 2.9F, 4.8F, 32.07F}, Canvas, false);
            }
        }
        else if (region == RegionType::Plain) {
            for (int i = 0; i < 7; ++i) {
                float const z = 10 + i * 1.65F;
                patch({-22, z}, {-6, z + 1.25F}, Road);
                block({-22, 0, z}, {-6, 0.48F, z + 0.95F}, i % 3 == 0 ? Foliage : Canvas, false);
            }
        }
        else if (timber) {
            for (int i = 0; i < 6; ++i) {
                float const z = 10 + (i % 3) * 0.65F;
                float const y = (i / 3) * 0.6F;
                block({-18, y, z}, {-10, y + 0.61F, z + 0.62F}, Wood, true, BlockShape::CylinderX);
            }
        }
        else if (region == RegionType::Highlands) {
            first = data.blocks.size();
            block({-21, 0, 10}, {-12, 10, 19}, Stone);
            block({-22, 10, 9}, {-11, 15, 20}, Roof, true, BlockShape::GableX);
            block({-19, 8, 12}, {-17, 18, 14}, Stone);
            for (float x : {-19.F, -16.F})
                block({x, 1, 9.8F}, {x + 1.5F, 4, 10}, Window, false);
            finish_building(data, first,
                            {{origin + glm::vec2{-21, 10}, origin + glm::vec2{-12, 19}},
                             0,
                             {"watchtower", 10, 5, 2}});
        }
        else {
            block({-15, 0, 10}, {-11, 1, 14}, Stone, true, BlockShape::CylinderY);
            block({-14.6F, 1, 10.4F}, {-11.4F, 1.06F, 13.6F}, Window, false, BlockShape::CylinderY);
            for (float x : {-15.F, -11.F})
                block({x, 0, 12}, {x + 0.22F, 3.5F, 12.22F}, Wood);
            block({-15.4F, 2.7F, 12}, {-10.5F, 3, 12.3F}, Wood);
        }
    }
}

} // namespace lc1
