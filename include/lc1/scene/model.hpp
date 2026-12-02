#pragma once

#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/model-instance.hpp"

#include <array>
#include <optional>
#include <vector>

namespace lc1::scene {

// GpuModel and any material override are borrows, alive and unmoved until removal.
struct Model {
    GpuModel const *model = nullptr;
    ModelInstance pose{definition(model)};
    MaterialInfo const *material = nullptr;
    glm::mat4 world_transform{1.0F};
    bool casts_shadow = true;
    bool depth_bias = false;
    bool visible = true;
    // View-only controls; retained draws still participate in shadows and GI.
    bool view_visible = true;
    bool use_view_indices = false;
    std::vector<bool> view_hidden_nodes{};
    std::optional<std::array<glm::vec3, 2>> local_bounds{};

    glm::mat4 node_world_matrix(std::size_t node) const;

  private:
    static ModelDefinition const &definition(GpuModel const *model);
};

} // namespace lc1::scene
