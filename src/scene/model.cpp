#include "lc1/scene/model.hpp"
#include "lc1/error.hpp"

namespace lc1::scene {
ModelDefinition const &Model::definition(GpuModel const *model)
{
    if (!model)
        fail("scene model requires a GPU model");
    return model->definition();
}

glm::mat4 Model::node_world_matrix(std::size_t node) const
{
    return pose.node_world_matrix(node, world_transform);
}

} // namespace lc1::scene
