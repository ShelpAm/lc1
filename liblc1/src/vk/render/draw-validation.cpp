#include "draw-validation.hpp"

namespace lc1 {

void validate_draws(FrameResources const &resources, vk::Extent2D extent,
                    std::span<DrawItem const> draws)
{
    if (extent.width == 0 || extent.height == 0)
        throw Error("cannot render to a target with a zero extent");
    if (draws.size() > resources.objects.indices.size())
        throw Error("draw count {} exceeds frame object capacity {}", draws.size(),
                    resources.objects.indices.size());
    for (std::size_t i = 0; i < draws.size(); ++i) {
        if (!draws[i].mesh || !draws[i].material)
            throw Error("draw {} requires a mesh and material", i);
        if (draws[i].view_index_count &&
            (*draws[i].view_index_count > draws[i].mesh->triangle_count() * 3 ||
             *draws[i].view_index_count % 3 != 0))
            throw Error("view index prefix must contain complete triangles within the mesh");
        validate_material(*draws[i].material);
        if (draws[i].material->normal.texture != nullptr &&
            draws[i].material->triplanar_scale == 0 && !draws[i].mesh->has_tangents())
            throw Error("draw {} uses a normal map but its mesh has no valid tangent frame", i);
        if (glm::determinant(glm::mat3{draws[i].model_matrix}) == 0.0F)
            throw Error("draw {} has a singular model transform", i);
    }
}

} // namespace lc1
