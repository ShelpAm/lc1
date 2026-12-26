#include "lc1/game/ui/travel-map.hpp"
#include "lc1/game/ui/translations.hpp"

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <numbers>
#include <span>
#include <vector>

namespace lc1 {
std::vector<PinIndicator> pin_indicators(std::span<glm::vec2 const> pins, glm::vec2 player,
                                         glm::vec2 heading, glm::vec2 viewport, glm::vec2 cell)
{
    std::vector<PinIndicator> result;
    result.reserve(pins.size());
    std::array<std::vector<std::size_t>, 4> edges;
    auto const half = (viewport - cell) * .5F;
    auto const right = glm::vec2{-heading.y, heading.x};
    for (auto pin : pins) {
        auto const delta = pin - player;
        float const distance = glm::length(delta);
        // Ground bearings stay meaningful behind the eye and when the camera looks down.
        bool const arrived = distance < .5F;
        auto const direction =
            arrived ? glm::vec2{}
                    : glm::vec2{glm::dot(delta, right), -glm::dot(delta, heading)} / distance;
        auto const ray = arrived ? glm::vec2{0, -1} : direction;
        auto const ratios = glm::abs(ray) / half;
        int const axis = ratios.x > ratios.y ? 0 : 1;
        edges[2 * axis + (ray[axis] > 0)].push_back(result.size());
        result.push_back({viewport * .5F + ray / ratios[axis], direction, distance});
    }

    // Leave a square at each end of the side columns for the HUD and horizontal rows.
    for (std::size_t edge = 0; edge < edges.size(); ++edge) {
        auto &indices = edges[edge];
        if (indices.empty())
            continue;
        int const along = edge < 2 ? 1 : 0;
        auto center = [&](std::size_t i) -> float & { return result[i].center[along]; };
        std::ranges::stable_sort(indices, {}, center);
        float const margin = along == 1 ? cell.x : 0.F;
        float const spacing = cell[along];
        float first = margin + .5F * spacing;
        float last = viewport[along] - first - spacing * static_cast<float>(indices.size() - 1);
        for (auto i : indices) {
            center(i) = std::min(std::max(center(i), first), last);
            first = center(i) + spacing;
            last += spacing;
        }
    }
    return result;
}

bool TravelMap::open() const
{
    return open_;
}

bool TravelMap::regional() const
{
    return regional_;
}

std::span<glm::vec2 const> TravelMap::pins() const
{
    return pins_;
}

void TravelMap::toggle()
{
    open_ = !open_;
    if (open_) {
        focus_.reset();
        zoom_ = 1;
    }
}

void TravelMap::switch_view()
{
    regional_ = !regional_;
}

void TravelMap::recenter()
{
    regional_ = true;
    focus_.reset();
    zoom_ = 1;
}

namespace {
constexpr auto ink = IM_COL32(64, 43, 30, 255);
constexpr auto paper = IM_COL32(255, 237, 191, 255);
constexpr auto gold = IM_COL32(224, 181, 105, 255);
constexpr auto rust = IM_COL32(159, 57, 34, 255);
constexpr auto night = IM_COL32(35, 32, 32, 255);

struct Chart {
    ImVec2 min, max;
    glm::vec2 focus;
    float scale;

    ImVec2 project(glm::vec2 p) const
    {
        auto const d = (p - focus) * scale;
        return (min + max) * .5F + ImVec2{d.x, d.y};
    }

    glm::vec2 ground(ImVec2 p) const
    {
        auto const d = p - (min + max) * .5F;
        return focus + glm::vec2{d.x, d.y} / scale;
    }

    bool contains(ImVec2 p) const
    {
        return min.x <= p.x && p.x <= max.x && min.y <= p.y && p.y <= max.y;
    }
};

float width(std::string_view text, float size)
{
    return ImGui::GetFont()
        ->CalcTextSizeA(size, FLT_MAX, 0, text.data(), text.data() + text.size())
        .x;
}

void lettering(ImDrawList &draw, ImVec2 center, std::string_view text, float size, ImU32 color,
               bool halo = false)
{
    auto const p = center - ImVec2{width(text, size), size} * .5F;
    auto write = [&](ImVec2 at, ImU32 tint) {
        draw.AddText(ImGui::GetFont(), size, at, tint, text.data(), text.data() + text.size());
    };
    if (halo)
        for (auto delta : {ImVec2{-1, 0}, ImVec2{1, 0}, ImVec2{0, -1}, ImVec2{0, 1}})
            write(p + delta, paper);
    write(p, color);
}

// Ground-anchored pen strokes keep their shape while panning.
float grain(int x, int y)
{
    auto n = static_cast<unsigned>(x) * 0x9e3779b9U + static_cast<unsigned>(y) * 0x85ebca6bU;
    n = (n ^ (n >> 16)) * 0x7feb352dU;
    return static_cast<float>((n ^ (n >> 15)) & 65535U) / 65535.F;
}

// A world-map sample may span many tiles. Keep narrow rivers continuous by
// inking contiguous wet runs at native resolution, skipping dry chunks.
std::vector<GroundBounds> waterways(Continent const &continent)
{
    std::vector<GroundBounds> runs;
    auto const tile = continent.tile_size();
    auto const min = continent.bounds().min;
    for (std::size_t y = 0; y < continent.rows(); ++y) {
        for (std::size_t x = 0; x < continent.columns();) {
            auto const at = min + glm::vec2{x, y} * tile;
            if (x % Continent::chunk_tiles == 0 && !continent.chunk_at(at).inland_water) {
                x += Continent::chunk_tiles;
                continue;
            }
            ++x;
            if (continent.tile_at(at + tile * .5F)->water_depth <= 0)
                continue;
            if (!runs.empty() && runs.back().min.y == at.y && runs.back().max.x == at.x)
                runs.back().max.x += tile;
            else
                runs.push_back({at, at + tile});
        }
    }
    return runs;
}

void terrain(ImDrawList &draw, Chart const &chart, Continent const &continent, float unit,
             bool regional)
{
    // A continuous wash across a bounded grid, with separate ink for the coast.
    // The samples are independent of the number of terrain chunks currently in the 3D scene.
    constexpr std::array palette{
        glm::vec3{224, 200, 140}, glm::vec3{145, 161, 107}, glm::vec3{170, 145, 117},
        glm::vec3{218, 165, 104}, glm::vec3{186, 161, 122}, glm::vec3{215, 213, 184},
        glm::vec3{126, 153, 123}, glm::vec3{185, 186, 125}, glm::vec3{96, 139, 137}};
    auto const extent = chart.max - chart.min;
    float const step = std::max(extent.x / 304, extent.y / 192);
    auto const start = glm::floor(chart.ground(chart.min) * (chart.scale / step));
    auto const cols = static_cast<int>(std::ceil(extent.x / step)) + 2;
    auto const rows = static_cast<int>(std::ceil(extent.y / step)) + 2;
    auto const first = chart.project(start * (step / chart.scale));
    auto point = [&](int x, int y) { return first + ImVec2{float(x), float(y)} * step; };

    struct Sample {
        RegionType type;
        float height;
        bool wet;
    };

    std::vector<Sample> field(cols * rows);
    auto sample = [&](int x, int y) -> Sample & { return field[y * cols + x]; };
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < cols; ++x) {
            auto const ground = chart.ground(point(x, y));
            auto const tile = continent.tile_at(ground);
            auto const type = tile ? continent.region(tile->region)->type : RegionType::Sea;
            if (regional && tile) {
                auto const relief = continent.geography(ground);
                sample(x, y) = {type, relief.x, relief.y > 0};
            }
            else
                sample(x, y) = {type, tile ? tile->elevation : 0, false};
        }

    auto const uv = ImGui::GetFontTexUvWhitePixel();
    // A single shared grid fits in the 16-bit local index range of an ImGui draw command.
    draw.PrimReserve(6 * (rows - 1) * (cols - 1), rows * cols);
    auto const base = draw._VtxCurrentIdx;
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < cols; ++x) {
            auto const p = point(x, y);
            auto const v = sample(x, y);
            auto const &left = sample(std::max(0, x - 1), y);
            auto const &up = sample(x, std::max(0, y - 1));
            auto const shore = v.type == RegionType::Sea;
            auto color = palette[std::to_underlying(v.type)];
            if (shore) {
                float distance = 1;
                for (int d : {1, 3, 6}) {
                    if (sample(std::max(0, x - d), y).type != RegionType::Sea ||
                        sample(std::min(cols - 1, x + d), y).type != RegionType::Sea ||
                        sample(x, std::max(0, y - d)).type != RegionType::Sea ||
                        sample(x, std::min(rows - 1, y + d)).type != RegionType::Sea) {
                        distance = d / 7.F;
                        break;
                    }
                }
                color = glm::mix(glm::vec3{215, 216, 169}, color, distance);
            }
            else if (v.wet)
                color = {85, 143, 143};
            else {
                if (regional && v.type == RegionType::Plain) {
                    // Layer pale meadow pigment over the ochre lowlands.
                    color = glm::mix(color, glm::vec3{167, 175, 111},
                                     glm::smoothstep(0.F, 10.F, v.height));
                }
                float const slope = (2 * v.height - left.height - up.height) * chart.scale;
                color += std::clamp(slope * 7.F, -35.F, 24.F);
            }
            int const i = static_cast<int>(start.x) + x, j = static_cast<int>(start.y) + y;
            float const wash = grain(i, j) * 16 + grain(i / 6, j / 6) * 6 - 11;
            auto const edge = std::min(
                {p.x - chart.min.x, chart.max.x - p.x, p.y - chart.min.y, chart.max.y - p.y});
            color += wash - std::max(0.F, 42.F - edge / unit) * .95F;
            auto const c = glm::ivec3{glm::clamp(color, 0.F, 255.F)};
            draw.PrimWriteVtx(p, uv, IM_COL32(c.r, c.g, c.b, 255));
            if (x && y) {
                auto const k = base + y * cols + x;
                for (auto idx : {k - cols - 1, k - cols, k, k, k - 1, k - cols - 1})
                    draw.PrimWriteIdx(static_cast<ImDrawIdx>(idx));
            }
        }

    // Join the crossings at the middles of the four sides of each coastal cell.
    for (int y = 1; y < rows; ++y)
        for (int x = 1; x < cols; ++x) {
            bool const a = sample(x - 1, y - 1).type == RegionType::Sea;
            bool const b = sample(x, y - 1).type == RegionType::Sea;
            bool const c = sample(x, y).type == RegionType::Sea;
            bool const d = sample(x - 1, y).type == RegionType::Sea;
            if (a == b && a == c && a == d)
                continue;
            ImVec2 from{};
            bool pending = false;
            auto edge = [&](float u, float v) {
                auto const to = point(x, y) - ImVec2{u, v} * step;
                if (pending) {
                    draw.AddLine(from, to, IM_COL32(250, 224, 158, 200), 3.6F * unit);
                    draw.AddLine(from, to, IM_COL32(89, 70, 45, 245), 1.3F * unit);
                }
                from = to;
                pending = !pending;
            };
            if (a != b)
                edge(.5F, 1);
            if (b != c)
                edge(0, .5F);
            if (c != d)
                edge(.5F, 0);
            if (d != a)
                edge(1, .5F);
        }

    // Small relief illustrations in the local biome.
    float const spacing = 18 * unit;
    auto const cell = glm::floor(chart.ground(chart.min) * (chart.scale / spacing));
    auto const origin = chart.project(cell * (spacing / chart.scale));
    for (int y = 0; origin.y + y * spacing < chart.max.y + spacing; ++y)
        for (int x = 0; origin.x + x * spacing < chart.max.x + spacing; ++x) {
            int const i = x + static_cast<int>(cell.x), j = y + static_cast<int>(cell.y);
            float const a = grain(i, j), b = grain(j, i + 13);
            auto const p = origin + ImVec2{x + a, y + b} * spacing;
            auto const tile = continent.tile_at(chart.ground(p));
            auto const type = tile ? continent.region(tile->region)->type : RegionType::Sea;
            float const s = unit * (.65F + .65F * grain(i + 42, j));
            auto q = [&](float u, float v) { return p + ImVec2{u, v} * s; };
            using enum RegionType;
            if (type == Sea) {
                if (a < .16F) {
                    draw.AddBezierQuadratic(q(-9, 0), q(-5, -2), p, IM_COL32(255, 244, 199, 122),
                                            unit);
                    draw.AddBezierQuadratic(p, q(4, -2), q(8, 0), IM_COL32(255, 244, 199, 122),
                                            unit);
                    draw.AddLine(q(-3, 2), q(5, 2), IM_COL32(41, 81, 75, 96), unit);
                }
            }
            else if (tile->water_depth > 0)
                continue;
            else if (type == Mountain || type == Highlands || tile->elevation > 600) {
                auto const top = q(4 * a - 2, -13 - 10 * b);
                auto const ridge = q(-6 - 4 * a, -5);
                auto const shoulder = q(6, -6 - 3 * b);
                draw.AddQuadFilled(q(-16, 4), ridge, top, q(-2, 4), IM_COL32(237, 211, 161, 237));
                draw.AddQuadFilled(top, shoulder, q(15, 5), q(-2, 4), IM_COL32(131, 102, 75, 215));
                ImVec2 const edge_points[]{q(-16, 4), ridge, top, shoulder, q(15, 5)};
                draw.AddPolyline(edge_points, 5, ink, unit);
                draw.AddTriangleFilled(top, q(4, -9), q(-5, -9), paper);
                draw.AddTriangleFilled(q(-2, -11), q(2, -9), q(-2, -5), paper);
                for (int k = 0; k < 5; ++k)
                    draw.AddLine(q(0, 2 - 2.3F * k), q(10 - 1.3F * k, 4 - 2.F * k),
                                 IM_COL32(69, 48, 29, 144), unit);
                draw.AddLine(ridge, q(-8, 0), IM_COL32(105, 74, 41, 150), unit);
            }
            else if (type == Forest || type == Taiga) {
                for (float h : {-4.F, 3.F}) {
                    draw.AddLine(q(h, -6), q(h, 3), ink, unit);
                    for (float level : {0.F, -4.F}) {
                        draw.AddTriangleFilled(q(h - 5, level), q(h, level - 9), q(h + 5, level),
                                               IM_COL32(53, 80, 54, 225));
                        draw.AddLine(q(h - 4, level - 1), q(h, level - 8),
                                     IM_COL32(223, 218, 153, 210), unit);
                    }
                }
            }
            else if (a < .21F) {
                auto const pen = IM_COL32(125, 91, 43, 90);
                if (type == Wasteland)
                    draw.AddBezierQuadratic(q(-9, 1), q(-4, -5), q(7, 1), pen, unit);
                else {
                    draw.AddLine(q(-3, -2), p, pen, unit);
                    draw.AddLine(q(1, 0), q(3, -4), pen, unit);
                }
                draw.AddLine(q(-4, 2), q(6, 2), pen, unit);
            }
        }
}

// The outer medallion sets the radius for drawing, layout and hit testing.
void symbol(ImDrawList &draw, ImVec2 center, LocationType type, float radius)
{
    using enum LocationType;
    float const s = radius / 13.F;
    auto p = [&](float x, float y) { return center + ImVec2{x, y} * s; };
    auto line = [&](float x, float y, float u, float v, ImU32 color = ink) {
        draw.AddLine(p(x, y), p(u, v), color, 1.65F * s);
    };
    auto wall = [&](float x, float y, float w, float h, ImU32 fill = paper) {
        draw.AddRectFilled(p(x, y), p(x + w, y + h), fill);
        draw.AddRect(p(x, y), p(x + w, y + h), ink, 0, 1.4F * s);
    };
    auto roof = [&](float x, float y, float w, float h) {
        draw.AddTriangleFilled(p(x - w, y), p(x, y - h), p(x + w, y), rust);
        draw.AddTriangle(p(x - w, y), p(x, y - h), p(x + w, y), ink, 1.5F * s);
    };
    draw.AddCircleFilled(center, radius, IM_COL32(246, 221, 171, 235));
    draw.AddCircle(center, radius, IM_COL32(118, 80, 43, 230), 0, s);
    draw.AddEllipseFilled(p(1, 8), {10 * s, 2 * s}, IM_COL32(78, 46, 26, 85));
    switch (type) {
    case City:
    case Fortress:
        wall(-5, -7, 10, 14);
        if (type == City)
            roof(0, -6, 6, 7);
        for (float x : {-8.F, 8.F}) {
            wall(x - 3, -4, 6, 12);
            if (type == City)
                roof(x, -4, 4, 6);
            else
                for (float t : {-2.F, 2.F})
                    wall(x + t - 1, -7, 2, 3);
            line(x, -1, x, 2);
        }
        wall(-6, 1, 12, 7, gold);
        draw.AddCircleFilled(p(0, 5), 2.7F * s, ink);
        line(0, 5, 0, 8);
        break;
    case Town:
        wall(0, -3, 9, 11);
        roof(4, -3, 6, 8);
        wall(-10, 1, 11, 7);
        roof(-5, 1, 7, 7);
        line(-5, 4, -5, 8);
        line(5, 0, 5, 4);
        break;
    case Village:
        wall(-7, -1, 14, 9);
        roof(0, -1, 10, 8);
        wall(-2, 3, 4, 5, ink);
        break;
    case Farm:
        line(0, -9, 0, 11);
        for (float y : {-5.F, 0.F, 5.F})
            for (float side : {-1.F, 1.F}) {
                auto const leaf = p(side * 7, y - 4);
                draw.AddTriangleFilled(p(0, y + 2), leaf, p(side * 5, y + 2), gold);
                draw.AddTriangle(p(0, y + 2), leaf, p(side * 5, y + 2), ink, s);
            }
        break;
    case Mill:
        draw.AddQuadFilled(p(-3, -3), p(3, -3), p(6, 9), p(-6, 9), paper);
        draw.AddQuad(p(-3, -3), p(3, -3), p(6, 9), p(-6, 9), ink, 1.5F * s);
        for (float x : {-1.F, 1.F})
            for (float y : {-1.F, 1.F})
                draw.AddTriangleFilled(p(0, -2), p(x * 5, y * 8 - 2), p(x * 9, y * 4 - 2), ink);
        draw.AddCircleFilled(p(0, -2), 2 * s, rust);
        break;
    case Port:
        draw.AddCircle(p(0, -8), 3 * s, ink, 12, 2 * s);
        line(0, -5, 0, 10);
        line(-6, -2, 6, -2);
        draw.AddBezierQuadratic(p(-10, 1), p(0, 18), p(10, 1), ink, 2.6F * s);
        for (float x : {-10.F, 10.F})
            draw.AddTriangleFilled(p(x, -2), p(x - 3, 4), p(x + 3, 4), ink);
        break;
    case Camp:
        draw.AddTriangleFilled(p(-12, 8), p(0, -10), p(12, 8), rust);
        draw.AddTriangle(p(-12, 8), p(0, -10), p(12, 8), ink, 1.5F * s);
        draw.AddTriangleFilled(p(-5, 7), p(0, -4), p(4, 7), paper);
        line(-2, -12, 2, -6);
        line(2, -12, -2, -6);
        break;
    case Ruins:
        for (float x : {-8.F, 0.F, 8.F}) {
            float const top = x == 8 ? -2.F : -9.F;
            wall(x - 2, top, 4, 8 - top);
            wall(x - 3, top, 6, 2, gold);
        }
        line(-12, 8, 12, 8);
        break;
    case Watchtower:
        wall(-4, -3, 8, 11);
        wall(-7, -6, 14, 4, gold);
        roof(0, -6, 8, 6);
        line(0, 0, 0, 3);
        break;
    case Station:
        line(0, -10, 0, 9);
        wall(-10, -7, 17, 5);
        wall(-6, 0, 17, 5, gold);
        break;
    case Pasture:
        for (float x : {-8.F, 0.F, 8.F})
            wall(x - 1, -6, 2, 14);
        for (float y : {-4.F, 3.F})
            wall(-11, y, 22, 3, gold);
        break;
    case Quarry:
        line(-7, 9, 6, -7);
        draw.AddBezierQuadratic(p(-6, -9), p(6, -12), p(10, 2), ink, 3 * s);
        break;
    case Fishery:
        draw.AddEllipseFilled(p(-2, 0), {8 * s, 5 * s}, paper);
        draw.AddEllipse(p(-2, 0), {8 * s, 5 * s}, ink, 0, 12, 1.6F * s);
        draw.AddCircleFilled(p(-6, -1), s, ink);
        draw.AddTriangleFilled(p(5, 0), p(11, -6), p(11, 6), ink);
        break;
    case Wilderness:
        draw.AddQuadFilled(p(0, -10), p(7, 0), p(0, 10), p(-7, 0), rust);
        draw.AddQuad(p(0, -10), p(7, 0), p(0, 10), p(-7, 0), ink, s);
        draw.AddCircleFilled(center, 2.5F * s, paper);
        break;
    }
}

void player_pin(ImDrawList &draw, ImVec2 p, float s)
{
    draw.AddCircleFilled(p, 10 * s, ink);
    draw.AddCircleFilled(p, 8.5F * s, paper);
    draw.AddCircleFilled(p, 6.5F * s, rust);
    draw.AddCircleFilled(p, 3 * s, paper);
    for (ImVec2 d : {ImVec2{0, 1}, ImVec2{1, 0}, ImVec2{-1, 0}, ImVec2{0, -1}}) {
        auto const r = ImVec2{-d.y, d.x} * 2.5F * s;
        draw.AddTriangleFilled(p + d * 16 * s, p + d * 9 * s + r, p + d * 9 * s - r, ink);
    }
}

void compass(ImDrawList &draw, ImVec2 p, float s)
{
    draw.AddCircleFilled(p, 32 * s, IM_COL32(247, 220, 164, 155), 48);
    draw.AddCircle(p, 32 * s, ink, 48, s);
    draw.AddCircle(p, 26 * s, ink, 48, s);
    for (int i = 0; i < 32; ++i) {
        auto const angle = i * std::numbers::pi_v<float> / 16;
        auto const dir = ImVec2{std::sin(angle), -std::cos(angle)} * s;
        draw.AddLine(p + dir * 27, p + dir * 32, ink, s);
        if (i % 4)
            continue;
        auto const tip = p + dir * (i % 8 ? 23.F : 39.F);
        auto const side = ImVec2{-dir.y, dir.x} * (i % 8 ? 4.F : 6.F);
        draw.AddTriangleFilled(p, tip, p + side, i == 0 ? rust : ink);
        draw.AddTriangleFilled(p, p - side, tip, paper);
        draw.AddTriangle(p, p - side, tip, ink, s);
    }
    draw.AddCircleFilled(p, 5 * s, gold);
    draw.AddCircle(p, 5 * s, ink, 16, s);
    lettering(draw, p - ImVec2{0, 49 * s}, "N", 18 * s, ink, true);
}

std::string distance_label(float distance)
{
    return distance < 1000 ? std::format("{:.0f} m", distance)
                           : std::format("{:.1f} km", distance / 1000);
}

struct Marker {
    Location const *place;
    ImVec2 point;
    float radius;
};

struct Box {
    ImVec2 min, max;

    bool overlaps(Box other) const
    {
        return max.x > other.min.x && max.y > other.min.y && min.x < other.max.x &&
               min.y < other.max.y;
    }

    // The sheet axes and the segment normal are the three possible separating axes.
    bool intersects(ImVec2 a, ImVec2 b) const
    {
        if (std::max(a.x, b.x) < min.x || std::min(a.x, b.x) > max.x ||
            std::max(a.y, b.y) < min.y || std::min(a.y, b.y) > max.y)
            return false;
        auto const d = (min + max) * .5F - a;
        auto const extent = (max - min) * .5F;
        auto const normal = ImVec2{a.y - b.y, b.x - a.x};
        return std::abs(d.x * normal.x + d.y * normal.y) <=
               extent.x * std::abs(normal.x) + extent.y * std::abs(normal.y);
    }
};

void flag(ImDrawList &draw, ImVec2 p, float s, std::size_t number = 0)
{
    auto const top = p - ImVec2{0, 27} * s;
    auto const tip = top + ImVec2{20, 7} * s;
    auto const tail = top + ImVec2{0, 15} * s;
    draw.AddLine(top, p, ink, 4 * s);
    draw.AddLine(top, p, gold, 2 * s);
    constexpr auto blue = IM_COL32(32, 78, 154, 255);
    if (number) {
        auto const end = top + ImVec2{20, 18} * s;
        draw.AddRectFilled(top, end, blue, 2 * s);
        draw.AddRect(top, end, ink, 2 * s, 3 * s);
        draw.AddRect(top, end, paper, 2 * s, s);
        auto const label = std::to_string(number);
        lettering(draw, (top + end) * .5F, label, 16 * s * std::min(1.F, 16.F / width(label, 16)),
                  paper);
    }
    else {
        draw.AddTriangleFilled(top, tip, tail, paper);
        draw.AddTriangle(top, tip, tail, ink, 1.5F * s);
        draw.AddTriangleFilled(top + ImVec2{2, 2} * s, tip - ImVec2{3, 0} * s,
                               tail + ImVec2{2, -2} * s, blue);
    }
    draw.AddCircleFilled(p, 4 * s, ink);
    draw.AddCircleFilled(p, 2.5F * s, gold);
}

void road_stroke(ImDrawList &draw, std::span<ImVec2 const> points, float size, float unit)
{
    auto const count = static_cast<int>(points.size());
    draw.AddPolyline(points.data(), count, IM_COL32(124, 78, 43, 214), size + 1.6F * unit);
    draw.AddPolyline(points.data(), count, IM_COL32(252, 221, 152, 255), size);
}

struct Legend {
    std::vector<LocationType> places;
    bool player = false, road = false, pin = false;
    std::optional<LocationType> selected_place;
    bool selected_pin = false;
};

void legend(ImDrawList &draw, Chart const &chart, Legend const &key, MapText const &map, float unit)
{
    auto const hi = chart.max;
    auto const canvas = hi - chart.min;
    auto const mid = (chart.min + hi) * .5F;
    float const font = 19 * unit;
    auto const advance = [&](std::string_view label) { return width(label, font) + 58 * unit; };
    float total = 0;
    if (key.player)
        total += advance(map.player);
    if (key.pin)
        total += advance(map.pin);
    if (key.road)
        total += advance(map.road);
    for (auto type : key.places)
        total += advance(map.places.at(type).label);
    if (total == 0)
        return;
    auto const factor = std::min(1.F, canvas.x / total);
    auto const fs = font * factor;
    float cursor = mid.x - total * factor * .5F;
    auto const key_scale = unit * factor;
    auto entry = [&](std::string_view label, bool selected = false) {
        ImVec2 const p{cursor + 20 * key_scale, hi.y + 27 * unit};
        auto const end = cursor + advance(label) * factor;
        if (selected) {
            ImVec2 const a{cursor, p.y - 18 * key_scale},
                b{end - 5 * key_scale, p.y + 18 * key_scale};
            draw.AddRectFilled(a, b, IM_COL32(119, 55, 37, 255), 3 * key_scale);
            draw.AddRect(a, b, gold, 3 * key_scale);
        }
        lettering(draw, {p.x + 22 * key_scale + width(label, fs) * .5F, p.y}, label, fs, paper);
        cursor = end;
        return p;
    };
    if (key.player)
        player_pin(draw, entry(map.player), .9F * key_scale);
    if (key.pin)
        flag(draw, entry(map.pin, key.selected_pin) + ImVec2{-7, 12} * key_scale, .95F * key_scale);
    for (auto type : key.places)
        symbol(draw, entry(map.places.at(type).label, key.selected_place == type), type,
               16 * key_scale);
    if (key.road) {
        auto const road = entry(map.road);
        auto const half = ImVec2{12, 0} * key_scale;
        std::array const line{road - half, road + half};
        road_stroke(draw, line, 2.5F * key_scale, key_scale);
    }
}

glm::vec2 landmarks(ImDrawList &draw, Chart const &chart, Continent const &continent,
                    glm::vec2 player, Translations const &text, std::optional<float> region_zoom,
                    float unit, bool hovered, std::span<glm::vec2 const> pins, bool road_visible)
{
    draw.PushClipRect(chart.min, chart.max, true);
    auto const &id = continent.identity().id;
    auto const mouse = ImGui::GetIO().MousePos;
    auto const here = chart.project(player);
    auto const canvas = chart.max - chart.min;
    auto const icon_unit =
        unit * std::clamp(std::min(canvas.x / 1000, canvas.y / 600), 1.2F, 1.55F);
    // Follow regional zoom until a symbol would be too small to pick or obscure nearby buildings.
    auto const place_unit = icon_unit * std::clamp(region_zoom.value_or(1.F), .75F, 2.5F);
    auto const name_unit = std::clamp(place_unit, 1.05F * unit, 1.15F * unit);
    auto const player_radius = 16 * icon_unit;
    auto const square = [](ImVec2 p, float r) { return Box{p - ImVec2{r, r}, p + ImVec2{r, r}}; };
    std::vector<Box> occupied{square(here, player_radius),
                              square(chart.min + ImVec2{70, 83} * unit, 46 * unit),
                              {chart.max - ImVec2{140, 57} * unit, chart.max}};
    auto available = [&](Box box) {
        return chart.contains(box.min) && chart.contains(box.max) &&
               std::ranges::none_of(occupied, [&](Box other) { return other.overlaps(box); });
    };
    using enum LocationType;
    std::vector<Marker> markers;
    Legend key;
    key.player = chart.contains(here);
    key.road = road_visible;
    for (auto const &place : continent.locations()) {
        bool const major = place.type == City || place.type == Town || place.type == Fortress ||
                           place.type == Port;
        if (!region_zoom && !major && place.type != Village && place.type != Camp)
            continue;
        auto const p = chart.project(place.entrance);
        if (!chart.contains(p))
            continue;
        float const radius = place.type == City ? 20.F : major ? 15.F : region_zoom ? 12.F : 8.F;
        markers.push_back({&place, p, radius * place_unit});
    }
    std::ranges::stable_sort(markers, std::greater{}, &Marker::radius);
    // Give major places first choice of space for both the symbol and its label.
    // A leader always returns to the entrance, which remains the navigation target.
    Location const *highlight = nullptr;
    for (auto const &marker : markers) {
        auto const pin = marker.point;
        auto const r = marker.radius;
        auto const &place = *marker.place;
        for (ImVec2 d : {ImVec2{}, ImVec2{0, -1}, ImVec2{1, 0}, ImVec2{-1, 0}, ImVec2{0, 1},
                         ImVec2{1, -1}, ImVec2{-1, 1}, ImVec2{1, 1}, ImVec2{-1, -1}}) {
            auto const p = pin + d * (r + std::max(r, player_radius) + 4 * unit);
            auto const box = square(p, r + 2 * unit);
            if (!available(box))
                continue;
            occupied.push_back(box);
            if (!std::ranges::contains(key.places, place.type))
                key.places.push_back(place.type);
            if (p.x != pin.x || p.y != pin.y) {
                draw.AddLine(pin, p, ink, unit);
                draw.AddCircleFilled(pin, 2 * unit, ink);
            }
            if (hovered && square(mouse, unit).overlaps(box))
                highlight = &place;
            if (region_zoom || (place.type != Village && place.type != Camp)) {
                auto const name = text.hud.place(id, "location", place);
                auto const size = (place.type == City ? 23.F : 19.F) * name_unit;
                auto const half = ImVec2{width(name, size) * .5F + 3 * unit, size * .5F + 2 * unit};
                auto const gap = r + 4 * unit;
                for (auto offset : {ImVec2{0, half.y + gap}, ImVec2{0, -half.y - gap},
                                    ImVec2{half.x + gap, 0}, ImVec2{-half.x - gap, 0}}) {
                    auto const at = p + offset;
                    Box const label{at - half, at + half};
                    if (!available(label))
                        continue;
                    occupied.push_back(label);
                    if (hovered && label.overlaps({mouse, mouse}))
                        highlight = &place;
                    lettering(draw, at, name, size, ink, true);
                    break;
                }
            }
            if (&place == highlight) {
                draw.AddCircleFilled(p, r + 4 * unit, paper);
                draw.AddCircle(p, r + 4 * unit, rust, 0, 2 * unit);
            }
            symbol(draw, p, place.type, r);
            break;
        }
    }
    if (key.player)
        player_pin(draw, here, icon_unit);
    // Lay flags out last so marking a place never moves its icon or label under the pointer.
    std::optional<glm::vec2> hovered_pin;
    auto const flag_box = [&](ImVec2 p) {
        return Box{p - ImVec2{5, 29} * icon_unit, p + ImVec2{21, 5} * icon_unit};
    };
    for (std::size_t i = 0; i < pins.size(); ++i) {
        auto const pin = pins[i];
        auto const anchor = chart.project(pin);
        if (!chart.contains(anchor))
            continue;
        key.pin = true;
        auto p = anchor;
        for (ImVec2 offset : {ImVec2{}, ImVec2{25, 0}, ImVec2{-41, 0}, ImVec2{0, -25},
                              ImVec2{0, 49}, ImVec2{25, 30}, ImVec2{-41, 30}}) {
            auto const candidate = anchor + offset * icon_unit;
            if (!available(flag_box(candidate)))
                continue;
            p = candidate;
            if (offset.x != 0 || offset.y != 0) {
                draw.AddLine(anchor, p, ink, unit);
                draw.AddCircleFilled(anchor, 2 * icon_unit, ink);
            }
            break;
        }
        auto const box = flag_box(p);
        occupied.push_back(box);
        if (hovered && (box.overlaps({mouse, mouse}) ||
                        square(anchor, 5 * icon_unit).overlaps({mouse, mouse})))
            hovered_pin = pin;
        flag(draw, p, icon_unit, pins.size() > 1 ? i + 1 : 0);
    }
    draw.PopClipRect();
    std::ranges::sort(key.places);
    if (hovered_pin)
        key.selected_pin = true;
    else if (highlight)
        key.selected_place = highlight->type;
    legend(draw, chart, key, text.map, unit);
    if (!hovered)
        return region_zoom ? chart.focus : player;

    auto const point = hovered_pin ? *hovered_pin
                       : highlight ? highlight->entrance
                                   : chart.ground(mouse);
    auto const roads = continent.roads();
    auto const road = std::ranges::find_if(
        roads, [&](Road const &r) { return r.contains(point, 3 * unit / chart.scale); });
    if (!highlight && !hovered_pin && road == roads.end())
        return point;
    if (highlight || hovered_pin)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, night);
    ImGui::PushStyleColor(ImGuiCol_Border, gold);
    ImGui::PushStyleColor(ImGuiCol_Text, paper);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{14, 10} * unit);
    if (ImGui::BeginTooltip()) {
        if (hovered_pin || highlight) {
            auto title = text.map.pin;
            auto const *description = &text.map.remove_pin;
            if (!hovered_pin) {
                auto const &category = text.map.places.at(highlight->type);
                auto const name = text.hud.place(id, "location", *highlight);
                title = name == category.label ? category.label
                                               : std::format("{}   ·   {}", name, category.label);
                description = &category.description;
            }
            auto const info =
                std::format("{}    {}", text.hud.place(id, "region", *continent.region_at(point)),
                            distance_label(glm::distance(player, point)));
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(gold), "%s", title.c_str());
            ImGui::TextUnformatted(info.c_str());
            ImGui::Separator();
            ImGui::PushTextWrapPos(270 * unit);
            ImGui::TextUnformatted(description->c_str());
            ImGui::PopTextWrapPos();
        }
        else {
            auto const label = text.hud.place(id, "road", *road);
            ImGui::TextUnformatted(label.data(), label.data() + label.size());
        }
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return point;
}

bool draw_paths(ImDrawList &draw, Chart const &chart, Continent const &continent, bool regional,
                float unit)
{
    auto const view = Box{chart.min, chart.max};
    if (regional) {
        for (auto const &place : continent.locations()) {
            auto const a = chart.project(place.bounds.min), b = chart.project(place.bounds.max);
            if (!view.overlaps({a, b}))
                continue;
            draw.AddRectFilled(a, b, IM_COL32(166, 103, 57, 48), 2);
            draw.AddRect(a, b, IM_COL32(113, 79, 39, 114), 2, unit);
        }
        for (auto const &patch : continent.patches()) {
            auto const a = chart.project(patch.bounds.min), b = chart.project(patch.bounds.max);
            if (view.overlaps({a, b}))
                draw.AddRectFilled(a, b,
                                   patch.surface == ContinentSurface::Canvas
                                       ? IM_COL32(175, 131, 54, 175)
                                       : IM_COL32(255, 233, 181, 200));
        }
        for (auto const &building : continent.foundations()) {
            auto const a = chart.project(building.bounds.min),
                       b = chart.project(building.bounds.max);
            if (!view.overlaps({a, b}))
                continue;
            draw.AddRectFilled(a, b, IM_COL32(161, 97, 61, 200));
            draw.AddRect(a, b, IM_COL32(85, 54, 37, 190));
        }
    }
    bool visible = false;
    std::vector<ImVec2> points;
    for (auto const &road : continent.roads()) {
        auto const size = std::max(1.6F * unit, road.width * chart.scale);
        auto const edge = ImVec2{1, 1} * (.5F * size + .8F * unit);
        Box const clip{view.min - edge, view.max + edge};
        points.clear();
        bool on_sheet = false;
        for (auto p : road.points) {
            auto const next = chart.project(p);
            if (!points.empty() && clip.intersects(points.back(), next))
                on_sheet = true;
            points.push_back(next);
        }
        if (!on_sheet)
            continue;
        visible = true;
        road_stroke(draw, points, size, unit);
    }
    return visible;
}
} // namespace

void TravelMap::draw_guidance(glm::vec2 player, glm::vec2 heading, float scale) const
{
    auto const *viewport = ImGui::GetMainViewport();
    auto const size = viewport->WorkSize;
    if (size.x <= 0 || size.y <= 0)
        return;
    // Leave room even when all pins lie on the same bearing.
    float const count = static_cast<float>(pins_.size());
    constexpr glm::vec2 badge{134, guidance_height};
    float const unit = std::min({scale, size.x / (std::max(2.F, count) * badge.x),
                                 size.y / (2 * badge.x + count * badge.y)});
    auto const cell = badge * unit;
    auto const indicators = pin_indicators(pins_, player, heading, {size.x, size.y}, cell);
    auto &draw = *ImGui::GetForegroundDrawList();
    for (std::size_t i = 0; i < indicators.size(); ++i) {
        auto const &[center, direction, distance] = indicators[i];
        auto const p = viewport->WorkPos + ImVec2{center.x, center.y};
        auto const half = ImVec2{62, 17} * unit;
        draw.AddRectFilled(p - half, p + half, IM_COL32(31, 27, 26, 238), 7 * unit);
        draw.AddRect(p - half, p + half, gold, 7 * unit, 1.4F * unit);
        flag(draw, p + ImVec2{-23, 11} * unit, .85F * unit, pins_.size() > 1 ? i + 1 : 0);
        auto const label = std::format("{} m", std::lround(distance));
        auto const font = 20 * unit * std::min(1.F, 58.F / width(label, 20));
        lettering(draw, p + ImVec2{29, 0} * unit, label, font, paper);

        auto const dial = p - ImVec2{44, 0} * unit;
        draw.AddCircleFilled(dial, 13 * unit, IM_COL32(32, 65, 93, 255));
        draw.AddCircle(dial, 13 * unit, gold, 0, unit);
        if (direction == glm::vec2{}) {
            draw.AddLine(dial + ImVec2{-6, 0} * unit, dial + ImVec2{-2, 5} * unit, paper,
                         2.5F * unit);
            draw.AddLine(dial + ImVec2{-2, 5} * unit, dial + ImVec2{7, -5} * unit, paper,
                         2.5F * unit);
            continue;
        }
        auto const forward = ImVec2{direction.x, direction.y} * unit;
        auto const side = ImVec2{-forward.y, forward.x};
        auto const tip = dial + forward * 11;
        auto const tail = dial - forward * 7;
        draw.AddTriangleFilled(tip, tail + side * 7, dial - forward * 3, paper);
        draw.AddTriangleFilled(tip, dial - forward * 3, tail - side * 7, gold);
    }
}

void TravelMap::draw(Continent const &continent, glm::vec2 player, Translations const &text)
{
    auto const &map = text.map;
    auto const *viewport = ImGui::GetMainViewport();
    auto const origin = viewport->WorkPos, size = viewport->WorkSize;
    if (size.x <= 0 || size.y <= 0)
        return;
    auto const unit =
        std::min({ImGui::GetStyle().FontScaleMain / 1.3F, size.x / 880, size.y / 540});
    ImGui::SetNextWindowPos(origin);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##travel_map", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoScrollWithMouse);
    auto &draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilledMultiColor(origin, origin + size, night, IM_COL32(60, 46, 36, 255), night,
                                 night);
    auto const mid = origin + size * .5F;
    auto const lo = origin + ImVec2{16, 68} * unit;
    auto const hi = origin + size - ImVec2{16, 90} * unit;
    auto const canvas = hi - lo;
    auto const bounds = continent.bounds();
    auto const span = bounds.max - bounds.min;
    auto const world_scale = std::min(canvas.x / span.x, canvas.y / span.y);
    auto const region_scale = std::max(3 * world_scale, std::min(canvas.x / 2150, canvas.y / 1400));

    // These are ImGui hit areas so a drag belongs to the control where it began.
    auto button = [&](char const *id, ImVec2 at, ImVec2 extent) {
        ImGui::SetCursorScreenPos(at - extent * .5F);
        return ImGui::InvisibleButton(id, extent);
    };
    float const top = origin.y + 35 * unit;
    auto tab = [&](bool region, std::string const &title) {
        ImVec2 const p{mid.x + (region ? 83 : -83) * unit, top};
        if (button(title.c_str(), p, ImVec2{160, 43} * unit) && regional_ != region)
            switch_view();
        bool const active = regional_ == region;
        auto const a = p - ImVec2{79, 20} * unit, b = p + ImVec2{79, 20} * unit;
        if (active || ImGui::IsItemHovered()) {
            draw.AddRectFilled(a, b,
                               active ? IM_COL32(119, 55, 37, 255) : IM_COL32(90, 71, 49, 255));
            draw.AddRect(a, b, gold);
            for (float x : {a.x, b.x})
                draw.AddQuadFilled({x, p.y - 5 * unit}, {x + 5 * unit, p.y}, {x, p.y + 5 * unit},
                                   {x - 5 * unit, p.y}, gold);
        }
        lettering(draw, p, title, 25 * unit, active ? paper : gold);
    };
    tab(false, map.world);
    tab(true, map.region);
    auto const close = ImVec2{hi.x - 62 * unit, top};
    if (button("close", close, ImVec2{122, 40} * unit))
        toggle();
    lettering(draw, close, text.menu.close, 20 * unit, ImGui::IsItemHovered() ? paper : gold);
    auto const bottom = hi.y + 63 * unit;
    auto const home = ImVec2{hi.x - 94 * unit, bottom};
    if (button("locate", home, ImVec2{185, 33} * unit))
        recenter();
    lettering(draw, home, std::format("Space   {}", map.locate), 18 * unit,
              ImGui::IsItemHovered() ? paper : gold);

    Chart chart{lo, hi, regional_ ? focus_.value_or(player) : (bounds.min + bounds.max) * .5F,
                regional_ ? region_scale * zoom_ : world_scale};
    ImGui::SetCursorScreenPos(lo);
    bool const clicked = ImGui::InvisibleButton("sheet", canvas);
    bool const over = ImGui::IsItemHovered();
    bool const mark = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    auto const &io = ImGui::GetIO();
    if (regional_) {
        if (over && io.MouseWheel != 0) {
            auto const anchor = chart.ground(io.MousePos);
            zoom_ = std::clamp(zoom_ * std::pow(1.3F, io.MouseWheel), .45F, 12.F);
            chart.scale = region_scale * zoom_;
            focus_ = chart.focus + anchor - chart.ground(io.MousePos);
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            focus_ = chart.focus - glm::vec2{io.MouseDelta.x, io.MouseDelta.y} / chart.scale;
        if (focus_) {
            *focus_ = glm::clamp(*focus_, bounds.min, bounds.max);
            chart.focus = *focus_;
        }
    }

    draw.PushClipRect(lo, hi, true);
    terrain(draw, chart, continent, unit, regional_);
    if (!regional_) {
        if (!waterways_)
            waterways_ = waterways(continent);
        for (auto const &run : *waterways_) {
            auto const margin = ImVec2{.65F, .55F} * unit;
            draw.AddRectFilled(chart.project(run.min) - margin, chart.project(run.max) + margin,
                               IM_COL32(65, 127, 134, 222));
        }
    }
    bool const road_visible = draw_paths(draw, chart, continent, regional_, unit);
    draw.PopClipRect();
    auto const target =
        landmarks(draw, chart, continent, player, text,
                  regional_ ? std::optional{zoom_} : std::nullopt, unit, over, pins_, road_visible);
    auto const *region = continent.region_at(target);
    if (!region)
        region = continent.region_at(player);
    if (region) {
        auto const name = text.hud.place(continent.identity().id, "region", *region);
        lettering(draw, {lo.x + 12 * unit + width(name, 24 * unit) * .5F, top}, name, 24 * unit,
                  paper);
    }
    draw.PushClipRect(lo, hi, true);
    compass(draw, lo + ImVec2{70, 83} * unit, unit);
    auto const length = 100 * unit / chart.scale;
    auto const magnitude = std::pow(10.F, std::floor(std::log10(length)));
    float const metres = (length >= 5 * magnitude   ? 5
                          : length >= 2 * magnitude ? 2
                                                    : 1) *
                         magnitude;
    auto const bar = ImVec2{hi.x - 78 * unit, hi.y - 22 * unit};
    auto const half = metres * chart.scale * .5F;
    draw.AddLine({bar.x - half, bar.y}, {bar.x + half, bar.y}, ink, 2 * unit);
    for (float x : {bar.x - half, bar.x, bar.x + half})
        draw.AddLine({x, bar.y - 5 * unit}, {x, bar.y + 3 * unit}, ink, 2 * unit);
    lettering(draw, bar - ImVec2{0, 16 * unit}, distance_label(metres), 18 * unit, ink, true);
    draw.PopClipRect();

    draw.AddRect(lo, hi, ink, 0, 3 * unit);
    draw.AddRect(lo - ImVec2{3, 3} * unit, hi + ImVec2{3, 3} * unit, gold, 0, unit);
    for (float x : {-1.F, 1.F})
        for (float y : {-1.F, 1.F}) {
            auto const corner = ImVec2{x > 0 ? lo.x : hi.x, y > 0 ? lo.y : hi.y};
            auto const u = ImVec2{x * unit, 0}, v = ImVec2{0, y * unit};
            draw.AddTriangleFilled(corner, corner + u * 24, corner + v * 24, night);
            draw.AddLine(corner + u * 26, corner + v * 26, gold, unit);
            draw.AddCircleFilled(corner + (u + v) * 6, 2.5F * unit, gold);
        }

    float const font = 18 * unit;
    lettering(draw, {lo.x + 76 * unit, bottom}, "Tab   " + (regional_ ? map.world : map.region),
              font, gold);
    lettering(draw, {mid.x, bottom}, regional_ ? map.navigate : map.explore, font, paper);
    if (mark) {
        auto const pin = std::ranges::find(pins_, target);
        if (pin != pins_.end())
            pins_.erase(pin);
        else if (continent.tile_at(target))
            pins_.push_back(target);
    }
    else if (clicked && !regional_ && continent.tile_at(target)) {
        recenter();
        focus_ = target;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

} // namespace lc1
