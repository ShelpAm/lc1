#pragma once
#include <glm/vec3.hpp>

namespace lc1 {
enum class ActionResult {
    Done,
    Unavailable,
    Funds,
    Capacity,
    Stock,
    Distance,
    Hostile,
    Busy,
    Leader,
    Squad,
    Layout,
    Target,
    Embargo,
    Ammo,
    Count
};

struct ActionFeedback {
    ActionResult result = ActionResult::Done;
    float remaining = 0;
    glm::vec3 hit_from{};

    void show(ActionResult value)
    {
        result = value;
        remaining = 2.5F;
    }
};
} // namespace lc1
