#pragma once

#include <array>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace lc1::scene {

enum class FireKind { Campfire, Torch, WallTorch, Furnace };

struct Fire {
    glm::vec3 position; // World-space anchor at the lower edge of the flame.
    float yaw = 0;      // Radians around +Y.
    FireKind kind = FireKind::Campfire;
    glm::vec3 scale{1}; // World metres per local metre of flow, positive on all axes.
    glm::vec2 trail{};  // World XZ displacement per metre above the anchor in the flow.
    float strength = 1;
    float phase = 0;
};

// Site-local metres. The wood meshes and heat sources share the same cylinders.
struct FireLog {
    glm::vec3 center;
    float radius;
    glm::vec3 axis;
    float half_length;
};

inline constexpr std::array<FireLog, 6> fire_logs{{
    {{-.013F, .077F, .14F}, .067F, {.9832068F, -.0359767F, .1789137F}, .328F},
    {{.023F, .071F, -.132F}, .061F, {.9982776F, .0429603F, .0399524F}, .365F},
    {{.141F, .172F, -.018F}, .064F, {-.2552330F, -.0916131F, .9625296F}, .341F},
    {{-.146F, .163F, .009F}, .056F, {.3611749F, .0807356F, .9289965F}, .322F},
    {{.017F, .26F, -.048F}, .049F, {.9116092F, -.0569076F, -.4070997F}, .355F},
    {{-.017F, .19F, .116F}, .037F, {.6830083F, -.4179056F, .5990447F}, .295F},
}};

} // namespace lc1::scene
