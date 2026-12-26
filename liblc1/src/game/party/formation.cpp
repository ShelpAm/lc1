#include "lc1/game/party/formation.hpp"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <numbers>
#include <ranges>

namespace lc1 {
bool Formation::returning() const
{
    using enum FormationOrder;
    return order == Move || order == Regroup || order == Retreat;
}

bool Formation::allows_pursuit(glm::vec2 position, glm::vec2 leader) const
{
    using enum FormationOrder;
    if (order == Advance || order == Charge)
        return true;
    if (returning() || order == Drill)
        return false;
    auto const origin = order == Follow ? leader : glm::vec2{x, z};
    return glm::distance(position, origin) <= defense_radius;
}

float Formation::pitch(float diameter) const
{
    if (shape == FormationShape::Unformed) {
        // Leave a lane for late arrivals even if both neighbours stopped short of their dots.
        return std::max(spacing, 2 * (diameter + FormationGoal{}.stop_distance()));
    }
    auto const multiplier = shape == FormationShape::Loose        ? 1.8F
                            : shape == FormationShape::ShieldWall ? .55F
                                                                  : 1.F;
    return std::max(diameter + .12F, spacing * multiplier);
}

namespace {
unsigned max_layers(FormationShape shape, unsigned n)
{
    using enum FormationShape;
    switch (shape) {
    case Wedge:
        return std::max(1U, n / 3);
    case Square:
        return std::max(1U, unsigned(std::sqrt(double(n))) / 2);
    case Circle: {
        unsigned layers = 1;
        // At least three in the centre ring, then seven more soldiers per outer ring.
        while ((layers + 1ULL) * (7ULL * (layers + 1) - 1) / 2 <= n)
            ++layers;
        return layers;
    }
    default:
        return n;
    }
}
} // namespace

bool Formation::supports_width() const
{
    using enum FormationShape;
    return shape == Line || shape == Loose || shape == ShieldWall || shape == Column;
}

unsigned Formation::effective_width() const
{
    auto const n = unsigned(members.size());
    if (!n || !supports_width())
        return 0;
    if (depth.value() && shape != FormationShape::Column)
        return 1 + (n - 1) / depth.value();
    return std::min(n, columns                               ? columns
                       : shape == FormationShape::Column     ? 2U
                       : shape == FormationShape::ShieldWall ? (n + 1) / 2
                                                             : n);
}

unsigned Formation::effective_depth() const
{
    auto const n = unsigned(members.size());
    if (!n || shape == FormationShape::Unformed)
        return 0;
    if (!supports_width()) {
        if (depth.value())
            return std::min(depth.value(), max_layers(shape, n));
        if (shape == FormationShape::Square && n >= 9)
            return (unsigned(std::sqrt(double(n))) + 1) / 2;
        return 1;
    }
    if (depth.value() && shape != FormationShape::Column)
        return std::min(n, depth.value());
    return 1 + (n - 1) / effective_width();
}

void Formation::set_width(unsigned width)
{
    if (!supports_width() && shape != FormationShape::Unformed)
        return;
    columns = width;
    depth = 0U;
}

LayoutOptions Formation::layout_options() const
{
    using enum FormationShape;
    using enum LayoutCommand;
    if (shape == Unformed)
        return {};
    auto const n = unsigned(members.size());
    auto const width = effective_width(), layers = effective_depth();
    LayoutOptions result{};
    result[0] = {Tighten, spacing > .8001F};
    result[1] = {Spread, spacing < 3.9999F};
    result[6] = {Automatic, true};
    if (supports_width()) {
        result[2] = {shape == Column ? MoreFiles : Widen, width < n};
        result[3] = {shape == Column ? FewerFiles : Narrow, width > 1};
        if (shape != Column) {
            result[4] = {MoreRows, layers < n};
            result[5] = {FewerRows, layers > 1};
        }
    }
    else {
        if (shape == Wedge) {
            result[2] = {OpenWedge, n >= 3 && wedge_angle.value() < 120};
            result[3] = {CloseWedge, n >= 3 && wedge_angle.value() > 60};
        }
        result[4] = {shape == Wedge ? Thicken : MoreLayers, layers < max_layers(shape, n)};
        result[5] = {shape == Wedge ? Thin : FewerLayers, layers > 1};
    }
    return result;
}

LayoutOptions common_layout_options(std::span<Formation const> groups)
{
    if (groups.empty())
        return Formation{}.layout_options();
    auto options = groups.front().layout_options();
    for (auto const &group : groups.subspan(1)) {
        auto const other = group.layout_options();
        for (auto [a, b] : std::views::zip(options, other)) {
            if (a.command != b.command)
                a = {};
            else
                a.enabled &= b.enabled;
        }
    }
    return options;
}

void Formation::adjust(LayoutCommand command)
{
    using enum LayoutCommand;
    switch (command) {
    case Tighten:
        spacing = std::max(.8F, spacing - .2F);
        break;
    case Spread:
        spacing = std::min(4.F, spacing + .2F);
        break;
    case Widen:
    case MoreFiles:
        set_width(effective_width() + 1);
        break;
    case Narrow:
    case FewerFiles:
        set_width(effective_width() - 1);
        break;
    case MoreRows:
    case MoreLayers:
    case Thicken:
        depth = effective_depth() + 1;
        columns = 0;
        break;
    case FewerRows:
    case FewerLayers:
    case Thin:
        depth = effective_depth() - 1;
        columns = 0;
        break;
    case OpenWedge:
        wedge_angle = wedge_angle.value() + 15;
        break;
    case CloseWedge:
        wedge_angle = wedge_angle.value() - 15;
        break;
    case Automatic:
        depth = 0U;
        columns = 0;
        wedge_angle = 90;
        spacing = Formation{}.spacing;
        break;
    case Unavailable:
        break;
    }
}

std::vector<FormationSlot> formation_slots(Formation const &group, float diameter)
{
    auto const n = static_cast<unsigned>(group.members.size());
    std::vector<FormationSlot> result;
    if (!n)
        return result;
    result.reserve(n);
    auto const angle = glm::radians(group.yaw);
    glm::vec2 const forward{-std::sin(angle), -std::cos(angle)}, right{-forward.y, forward.x};
    glm::vec2 const origin{group.x, group.z};
    using enum FormationShape;
    auto shape = group.shape;
    float const pitch = group.pitch(diameter);
    if (shape == Unformed) {
        // A ground order spreads the soldiers around the click. Follow has no ranks.
        auto const width =
            group.columns ? group.columns : unsigned(std::ceil(std::sqrt(double(n))));
        auto const rows = 1 + (n - 1) / width;
        for (unsigned row = 0; row < rows; ++row) {
            auto const count = n / rows + (row < n % rows);
            auto const center = origin + forward * (pitch * (.5F * (rows - 1) - row));
            for (unsigned col = 0; col < count; ++col)
                result.push_back(
                    {center + right * (pitch * (float(col) - .5F * (count - 1))), forward, true});
        }
        return result;
    }
    if (!group.passage && (shape == Circle || shape == Square) && n >= 2) {
        // A compact odd-sided square has a protected centre in addition to its frames.
        bool const centre =
            shape == Square && !group.depth.value() && n >= 9 && unsigned(std::sqrt(double(n))) % 2;
        auto const layers = group.effective_depth() - unsigned(centre);
        unsigned const step = shape == Circle ? 7 : 8;
        unsigned const base = n - unsigned(centre) - step * layers * (layers - 1) / 2;
        for (unsigned layer = layers; layer > 0; --layer) {
            unsigned const count =
                base / layers + (layer > layers - base % layers) + step * (layer - 1);
            if (shape == Circle || count < 4) {
                float const radius = .5F * pitch / std::sin(std::numbers::pi_v<float> / count);
                for (unsigned i = 0; i < count; ++i) {
                    float const a = 2 * std::numbers::pi_v<float> * i / count;
                    auto radial = forward * std::cos(a) + right * std::sin(a);
                    result.push_back({origin + radial * radius, radial, layer == layers});
                }
            }
            else {
                float const side = float((count + 3) / 4) * pitch;
                std::array normals{forward, right, -forward, -right};
                for (unsigned edge = 0; edge < 4; ++edge) {
                    unsigned const per_side = count / 4 + (edge < count % 4);
                    auto normal = normals[edge];
                    glm::vec2 tangent{-normal.y, normal.x};
                    for (unsigned i = 0; i < per_side; ++i) {
                        auto const offset = .5F * normal + (float(i) / per_side - .5F) * tangent;
                        result.push_back({origin + side * offset, normal, layer == layers});
                    }
                }
            }
        }
        if (centre)
            result.push_back({origin, forward, false});
        return result;
    }
    if (!group.passage && shape == Wedge && n >= 3) {
        auto const layers = group.effective_depth();
        auto angle = glm::radians(.5F * group.wedge_angle.value());
        float const sine = std::sin(angle);
        for (unsigned layer = 0; layer < layers; ++layer) {
            unsigned const count = n / layers + (layer < n % layers);
            // Separate nested Vs by one pitch measured perpendicular to each wing.
            auto tip = origin - forward * (pitch * layer / sine);
            for (unsigned i = 0; i < count; ++i) {
                float const distance = pitch * ((i + 1) / 2);
                auto arm = right * (i % 2 ? -sine : sine) - forward * std::cos(angle);
                result.push_back({tip + distance * arm, forward, layer == 0});
            }
        }
        return result;
    }
    auto const width = group.passage            ? std::min(n, group.passage)
                       : group.supports_width() ? group.effective_width()
                                                : n;
    auto const rows =
        group.passage || !group.supports_width() ? 1 + (n - 1) / width : group.effective_depth();
    for (unsigned row = 0; row < rows; ++row) {
        unsigned const rank =
            !group.passage && group.depth.value() && group.supports_width() && shape != Column
                ? n / rows + (row < n % rows)
                : std::min<unsigned>(n - result.size(), width);
        for (unsigned col = 0; col < rank; ++col)
            result.push_back(
                {origin + pitch * ((float(col) - .5F * (rank - 1)) * right - float(row) * forward),
                 forward, row == 0});
    }
    return result;
}

std::vector<glm::vec2> deployment_centers(std::vector<Formation> const &groups, glm::vec2 point,
                                          float yaw, unsigned columns, float diameter)
{
    glm::vec2 const right{std::cos(glm::radians(yaw)), -std::sin(glm::radians(yaw))};
    std::vector<glm::vec2> result;
    float total = 0;
    for (auto group : groups) {
        group.x = group.z = group.yaw = 0;
        group.passage = 0;
        if (columns)
            group.set_width(columns);
        float half = 0;
        for (auto slot : formation_slots(group, diameter))
            half = std::max(half, std::abs(slot.position.x));
        half += std::max(.8F, group.shape == FormationShape::Unformed ? .5F * group.pitch(diameter)
                                                                      : diameter * .5F + .4F);
        result.push_back(point + right * (total + half));
        total += 2 * half;
    }
    for (auto &p : result)
        p -= right * (total * .5F);
    return result;
}
} // namespace lc1
