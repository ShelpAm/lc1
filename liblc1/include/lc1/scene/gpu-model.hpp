#pragma once

#include "lc1/scene/model-definition.hpp"
#include "lc1/vk/render/material.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"
#include "lc1/vk/resources/gpu-texture.hpp"

#include <array>
#include <map>
#include <memory>

namespace lc1::scene {

// File-backed images can be shared across models. Pointers stay valid as ownership
// moves from an upload into the session.
struct ModelTextures {
    std::map<std::pair<std::filesystem::path, TextureColorSpace>, GpuTexture const *> lookup;
    std::vector<std::unique_ptr<GpuTexture>> owned;

    MaterialTexture load(Device const &device, std::filesystem::path const &path,
                         TextureColorSpace space, UploadBatch *batch);
};

// Shared runtime asset. Uploads meshes; retains bind geometry/weights only for skinning.
// Device must outlive this owner; wait for GPU uses before destruction. Instances
// borrow the definition and meshes, so this owner stays at a stable address.
class GpuModel {
  public:
    // Shared textures, when supplied, must outlive the model.
    GpuModel(Device const &device, ModelDefinition::Source model,
             MaterialInfo const &texture_overrides = {}, UploadBatch *batch = nullptr,
             ModelTextures *shared_textures = nullptr);
    // Adopt an uploaded mesh as a model with one identity root node.
    explicit GpuModel(GpuMesh mesh);
    // Adopt runtime resources together; every mesh-bearing node must resolve.
    GpuModel(std::vector<GpuMesh> meshes, ModelDefinition definition);
    GpuModel(GpuModel const &) = delete;
    GpuModel &operator=(GpuModel const &) = delete;
    GpuModel(GpuModel &&) = delete;
    GpuModel &operator=(GpuModel &&) = delete;
    ~GpuModel() = default;

    ModelDefinition const &definition() const &;
    ModelDefinition const &definition() const && = delete;

    std::span<SkinnedMesh const> skins() const { return skins_; }

    struct JointBounds {
        std::size_t node;
        std::array<glm::vec3, 2> bounds;
    };

    std::span<JointBounds const> joint_bounds() const { return joint_bounds_; }

    struct SkinBinding {
        GpuBuffer influences; // Static joint indices and weights per bind vertex.
        GpuBuffer indices;
        std::unique_ptr<GpuMesh> alternate_mesh;
        // Bind-space boxes indexed by palette entry. Only influenced joints contribute.
        std::vector<JointBounds> bounds;
        std::vector<VertexInfluences> blends;
        bool rigid = false;
    };

    SkinBinding const &skin_binding(std::size_t index) const { return skin_bindings_[index]; }

    bool has_embedded_materials() const;
    MaterialInfo const &embedded_material(std::size_t mesh_index) const;

    std::span<GpuMesh const> meshes() const &;
    std::span<GpuMesh const> meshes() const && = delete;

  private:
    // Upload before extracting the definition from the CPU model.
    std::vector<GpuMesh> meshes_;
    ModelDefinition definition_;
    std::vector<SkinnedMesh> skins_;
    std::vector<JointBounds> joint_bounds_;
    std::vector<SkinBinding> skin_bindings_;
    ModelTextures material_textures_;
    std::vector<MaterialInfo> materials_;
    std::vector<std::size_t> mesh_materials_;
};

} // namespace lc1::scene
