#pragma once
#include <cstdint>
#include <glm/vec2.hpp>
#include <rfl/DefaultVal.hpp>
#include <vector>

namespace lc1 {
enum class FormationShape { Column, Line, Loose, Wedge, ShieldWall, Square, Circle };
enum class FormationOrder { Follow, Move, Hold, Advance, Charge, Engage, Retreat, Regroup, Drill };

struct Formation {
    unsigned number = 1;
    FormationShape shape = FormationShape::Column;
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
    float pitch(float diameter) const;
};
enum class FormationAction {
    Assign,
    Disband,
    Shape,
    Order,
    Face,
    Spacing,
    Width,
    Kneel,
    Fire,
    Lob,
    Focus,
    Commander
};

struct FormationRequest {
    FormationAction action = FormationAction::Order;
    unsigned number = 0;
    std::vector<std::uint32_t> members{};
    FormationShape shape = FormationShape::Column;
    FormationOrder order = FormationOrder::Follow;
    glm::vec2 point{};
    float yaw = 0;
    unsigned columns = 0;
    float spacing = 1.35F;
    std::uint32_t target = 0;
    bool enabled = true;
};

struct FormationSlot {
    glm::vec2 position;
    glm::vec2 facing;
    bool front;
};

struct FormationGoal {
    FormationSlot slot;
    bool kneel;
    bool march;
    bool guard;
    float discipline;
};

// Centres of adjacent units for a shared map order, in formation number order.
std::vector<glm::vec2> deployment_centers(std::vector<Formation> const &groups, glm::vec2 point,
                                          float yaw, unsigned columns, float diameter);
std::vector<FormationSlot> formation_slots(Formation const &group, float diameter);
} // namespace lc1
