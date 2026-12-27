#pragma once
#include "lc1/game/character/character-intent.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/vec2.hpp>
#include <rfl/DefaultVal.hpp>
#include <span>
#include <vector>

namespace lc1 {
enum class FormationShape { Column, Line, Loose, Wedge, ShieldWall, Square, Circle, Unformed };
enum class FormationAdherence { Flexible, Strict };
enum class FormationOrder { Follow, Move, Hold, Advance, Charge, Engage, Retreat, Regroup, Drill };

enum class LayoutCommand : std::uint8_t {
    Tighten,
    Spread,
    Widen,
    Narrow,
    MoreRows,
    FewerRows,
    MoreFiles,
    FewerFiles,
    MoreLayers,
    FewerLayers,
    OpenWedge,
    CloseWedge,
    Thicken,
    Thin,
    Automatic,
    Unavailable
};

struct LayoutOption {
    LayoutCommand command = LayoutCommand::Unavailable;
    bool enabled = false;
};

using LayoutOptions = std::array<LayoutOption, 7>;

struct Formation {
    unsigned number = 1;
    FormationShape shape = FormationShape::Unformed;
    FormationOrder order = FormationOrder::Follow;
    std::vector<std::uint32_t> members{};
    std::uint32_t commander = 0;
    std::uint32_t target = 0;
    float x = 0, z = 0, yaw = 0;
    unsigned columns = 0;
    float spacing = 1.35F;
    bool kneel = false, fire = true;
    float morale = 1, training = 0;
    bool routing = false;
    float volley = 0;
    float leader_x = 0, leader_z = 0;
    unsigned passage = 0;
    rfl::DefaultVal<bool> lob{false}, focus{false};
    rfl::DefaultVal<unsigned> depth{0};
    rfl::DefaultVal<int> wedge_angle{90};
    rfl::DefaultVal<FormationAdherence> adherence{FormationAdherence::Flexible};
    static constexpr float defense_radius = 8.F;
    bool returning() const;
    bool allows_pursuit(glm::vec2 target, glm::vec2 leader) const;
    bool supports_width() const;
    unsigned effective_width() const;
    unsigned effective_depth() const;
    void set_width(unsigned width);
    void adjust(LayoutCommand command);
    LayoutOptions layout_options() const;

    float pitch(float diameter) const;
};

LayoutOptions common_layout_options(std::span<Formation const> groups);

enum class FormationAction {
    Assign,
    Disband,
    Shape,
    Order,
    Face,
    Spacing,
    AdjustLayout,
    Width,
    Kneel,
    Fire,
    Lob,
    Focus,
    Commander,
    Adherence
};

struct FormationRequest {
    FormationAction action = FormationAction::Order;
    unsigned number = 0;
    std::vector<std::uint32_t> members{};
    FormationShape shape = FormationShape::Unformed;
    FormationOrder order = FormationOrder::Follow;
    glm::vec2 point{};
    float yaw = 0;
    unsigned columns = 0;
    float spacing = 1.35F;
    std::uint32_t target = 0;
    bool enabled = true;
    LayoutCommand adjustment = LayoutCommand::Unavailable;
    FormationAdherence adherence = FormationAdherence::Flexible;
};

struct FormationSlot {
    glm::vec2 position;
    glm::vec2 facing;
    bool front;
};

struct FormationGoal {
    FormationSlot slot;
    bool kneel;
    Gait gait;
    bool guard;
    float discipline;
    // Motion of this slot under translation and rotation of the marching ranks (m/s).
    glm::vec2 velocity{};

    float stop_distance() const { return std::lerp(.24F, .09F, discipline); }
};

// Centres of adjacent units for a shared map order, in formation number order.
std::vector<glm::vec2> deployment_centers(std::vector<Formation> const &groups, glm::vec2 point,
                                          float yaw, unsigned columns, float diameter);
std::vector<FormationSlot> formation_slots(Formation const &group, float diameter);
} // namespace lc1
