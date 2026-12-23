#pragma once

#include "lc1/vk/render/render-data.hpp"

#include "lc1/vertex.hpp"
#include <array>
#include <glm/mat4x4.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace lc1 {

class GpuMesh;
class GpuBuffer;
struct MaterialInfo;

// One entry of "what to draw this frame", rebuilt every frame. Non-owning: the
// material parameters must survive record(); mesh, textures and samplers must
// survive GPU execution. Renderer snapshots parameters into the current frame slot.
struct DrawItem {
    GpuMesh const *mesh = nullptr;
    MaterialInfo const *material = nullptr;
    glm::mat4 model_matrix{1.0F};
    // Content that renders without casting, such as flat ground decals. Text is
    // never a draw item: it is drawn by the text pass and casts nothing.
    bool casts_shadow = true;
    // Pulls coplanar decals toward the camera in depth without moving their geometry.
    // Road overlays use this instead of relying on a large visual lift.
    bool depth_bias = false;
    // Null draws the entire mesh; zero keeps only its shadow/GI contribution.
    std::optional<std::uint32_t> view_index_count{};
    // Owned deformation snapshot; bind indices borrow the model asset, like mesh.
    std::shared_ptr<std::vector<Vertex> const> skinned_vertices{};
    std::shared_ptr<std::vector<glm::mat4x3> const> skin_palette{};
    GpuBuffer const *skin_input = nullptr; // Per-vertex group indices borrowed from GpuModel.
    std::size_t skin_offset = 0;           // Byte offset in the raster frame slot transform buffer.
    std::array<glm::vec3, 2> skinned_bounds{};
    bool skinned_has_tangents = false;
    GpuBuffer const *skin_indices = nullptr; // Same asset lifetime as skin_input.
    GpuMesh const *source_mesh = nullptr;
    bool outside_view = false;

    WaterPlacement water{};

    GpuMesh const *geometry_identity() const { return source_mesh ? source_mesh : mesh; }
};

} // namespace lc1
