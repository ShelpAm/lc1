#pragma once

#include "lc1/vertex.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/gtx/quaternion.hpp>
#include <initializer_list>
#include <span>
#include <vector>

namespace lc1 {

// A closed surface through elliptical cross-sections in a part's local space.
struct ProfileMesh {
    using V = glm::vec3;

    struct Ring {
        float y, x_radius, z_radius;
        float z_offset = 0, x_offset = 0;
        float pleat = 0;
    };

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    void loft(V center, std::span<Ring const> rings, V color, unsigned sides,
              glm::quat rotation = {1, 0, 0, 0})
    {
        // Positive-radius rings run from bottom to top. An end may narrow to a pole.
        auto const start = static_cast<std::uint32_t>(vertices.size());
        std::size_t const first = rings.front().x_radius == 0 ? 1 : 0;
        auto const end = rings.size() - (rings.back().x_radius == 0 ? 1U : 0U);
        // Split the UV seam so the last face interpolates to U=1, never across the atlas.
        auto const stride = sides + 1;
        for (auto i = first; i < end; ++i) {
            auto const &ring = rings[i];
            auto const base = static_cast<std::uint32_t>(vertices.size());
            for (unsigned j = 0; j <= sides; ++j) {
                float const angle = glm::two_pi<float>() * (j % sides) / sides;
                float const c = std::cos(angle), s = std::sin(angle);
                auto const point = [&](Ring const &r) {
                    float const fold = r.pleat == 0 ? 0 : r.pleat * std::cos(8 * angle);
                    return V{r.x_offset + (r.x_radius + fold) * c, r.y,
                             r.z_offset + (r.z_radius + fold) * s};
                };
                auto const up = point(i + 1 < rings.size() ? rings[i + 1] : ring) -
                                point(i > 0 ? rings[i - 1] : ring);
                V around{-ring.x_radius * s, 0, ring.z_radius * c};
                if (ring.pleat != 0)
                    around += ring.pleat * (std::cos(8 * angle) * V{-s, 0, c} -
                                            8 * std::sin(8 * angle) * V{c, 0, s});
                vertices.push_back(
                    {.position = center + rotation * point(ring),
                     .normal = rotation * glm::normalize(glm::cross(up, around)),
                     .color = color,
                     .uv = {static_cast<float>(j) / sides,
                            (rings.back().y - ring.y) / (rings.back().y - rings.front().y)}});
                if (i != first && j < sides) {
                    auto const a = base + j, b = a + 1;
                    indices.insert(indices.end(), {a - stride, a, b, a - stride, b, b - stride});
                }
            }
        }

        // Share the rim at a rounded pole. A flat cut needs a hard normal break.
        auto const last = static_cast<std::uint32_t>(vertices.size()) - stride;
        for (bool top : {false, true}) {
            auto const &r = top ? rings.back() : rings.front();
            auto const normal = rotation * V{0, top ? 1.F : -1.F, 0};
            auto const cap = static_cast<std::uint32_t>(vertices.size());
            vertices.push_back({.position = center + rotation * V{r.x_offset, r.y, r.z_offset},
                                .normal = normal,
                                .color = color,
                                .uv = {.5F, .5F}});
            auto rim = top ? last : start;
            if (r.x_radius == 0) {
                vertices[cap].uv.y = top ? 0.F : 1.F;
            }
            else {
                for (unsigned j = 0; j < sides; ++j) {
                    auto vertex = vertices[rim + j];
                    auto const angle = glm::two_pi<float>() * j / sides;
                    vertex.uv = {.5F + .5F * std::cos(angle), .5F + .5F * std::sin(angle)};
                    vertex.normal = normal;
                    vertices.push_back(vertex);
                }
                rim = cap + 1;
            }
            for (unsigned j = 0; j < sides; ++j) {
                auto const a = rim + j, b = rim + (r.x_radius == 0 ? j + 1 : (j + 1) % sides);
                indices.insert(indices.end(), {cap, top ? b : a, top ? a : b});
            }
        }
    }

    void loft(V center, std::initializer_list<Ring> rings, V color, unsigned sides = 12,
              glm::quat rotation = {1, 0, 0, 0})
    {
        loft(center, std::span{rings}, color, sides, rotation);
    }

    void oval(V center, V radii, V color, glm::quat rotation = {1, 0, 0, 0}, unsigned sides = 10)
    {
        // Spend fewer rings on tiny details such as studs, buttons and fingers.
        std::array<Ring, 7> sections{};
        auto rings = std::span<Ring>{sections};
        if (std::max({radii.x, radii.y, radii.z}) < .04F) {
            rings = rings.first(5);
            sides = std::min(sides, 8U);
        }
        rings.front().y = -radii.y;
        rings.back().y = radii.y;
        for (unsigned i = 1; i < rings.size() - 1; ++i) {
            float const latitude =
                glm::pi<float>() *
                (static_cast<float>(i) / static_cast<float>(rings.size() - 1) - .5F);
            float const width = std::cos(latitude);
            rings[i] = {radii.y * std::sin(latitude), radii.x * width, radii.z * width};
        }
        loft(center, rings, color, sides, rotation);
    }

    void rod(V from, V to, float radius, V color)
    {
        auto const axis = to - from;
        loft(from, {{0, radius, radius}, {glm::length(axis), radius, radius}}, color, 8,
             glm::rotation(V{0, 1, 0}, glm::normalize(axis)));
    }
};

inline void leather_boot(ProfileMesh &mesh, glm::vec3 sole, float scale,
                         ProfileMesh *foot = nullptr)
{
    constexpr glm::vec3 leather{.16F, .066F, .031F}, dark{.045F, .023F, .017F};
    auto const start = mesh.vertices.size();
    auto &shoe = foot ? *foot : mesh;
    auto const shoe_start = shoe.vertices.size();
    shoe.loft({},
              {{0, .073F, .143F, -.064F},
               {.005F, .079F, .147F, -.064F},
               {.019F, .08F, .147F, -.064F},
               {.024F, .078F, .145F, -.064F}},
              dark, 20);
    // A narrow welt separates the sole from the rounded toe box.
    shoe.loft({}, {{.021F, .079F, .147F, -.064F}, {.028F, .079F, .146F, -.064F}}, leather * .75F,
              20);
    constexpr auto upper = std::to_array<ProfileMesh::Ring>({{.026F, .078F, .144F, -.064F},
                                                             {.047F, .077F, .144F, -.064F},
                                                             {.062F, .075F, .14F, -.063F},
                                                             {.074F, .072F, .128F, -.056F},
                                                             {.086F, .068F, .107F, -.041F},
                                                             {.106F, .064F, .088F, -.02F},
                                                             {.131F, .059F, .074F, -.006F},
                                                             {.141F, .058F, .067F},
                                                             {.175F, .058F, .07F},
                                                             {.191F, .065F, .076F, .001F, 0, .003F},
                                                             {.203F, .061F, .069F, .004F},
                                                             {.221F, .063F, .071F, .004F, 0, .002F},
                                                             {.253F, .063F, .071F, .006F},
                                                             {.322F, .073F, .081F, .014F},
                                                             {.359F, .08F, .088F, .017F},
                                                             {.443F, .075F, .082F, .008F}});
    if (foot) {
        // Keep the leather continuous across the ankle as the sole rolls off the ground.
        auto section = [&](ProfileMesh &part, std::span<ProfileMesh::Ring const> rings) {
            auto const first = part.vertices.size();
            part.loft({}, rings, leather, 16);
            for (auto &vertex : std::span{part.vertices}.subspan(first))
                if (std::abs(vertex.normal.y) < 1)
                    vertex.uv.y =
                        (upper.back().y - vertex.position.y) / (upper.back().y - upper.front().y);
        };
        constexpr std::size_t ankle = 7;
        section(shoe, std::span{upper}.first(ankle + 1));
        section(mesh, std::span{upper}.subspan(ankle));
        mesh.oval({0, .141F, 0}, {.058F, .058F, .067F}, leather, {1, 0, 0, 0}, 16);
        for (auto &vertex : std::span{shoe.vertices}.subspan(shoe_start))
            vertex.position = sole + vertex.position * scale;
    }
    else
        mesh.loft({}, upper, leather, 16);
    mesh.loft({},
              {{.388F, .081F, .092F, .009F},
               {.395F, .086F, .097F, .009F},
               {.417F, .085F, .095F, .01F},
               {.427F, .082F, .092F, .011F},
               {.439F, .085F, .094F, .01F},
               {.449F, .083F, .091F, .01F}},
              leather * .83F, 20);
    mesh.loft({}, {{.142F, .062F, .072F}, {.166F, .061F, .071F}}, dark);
    for (auto &vertex : std::span{mesh.vertices}.subspan(start))
        vertex.position = sole + vertex.position * scale;
}
} // namespace lc1
