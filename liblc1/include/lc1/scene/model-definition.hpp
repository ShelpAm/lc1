#pragma once

#include "lc1/scene/animation.hpp"
#include "lc1/scene/mesh.hpp"
#include "lc1/scene/pbr-material.hpp"
#include "lc1/scene/skin.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace lc1::scene {

// Shared runtime hierarchy and clips; owns no CPU geometry or GPU resources.
class ModelDefinition {
  public:
    // A source owns the temporary geometry needed for import and upload.
    class Source;
    static Source load_from_file(std::filesystem::path const &path);
    static Source load_from_obj(std::filesystem::path const &path);
    // Reads active glTF clips without decoding textures or building meshes and skins.
    static std::map<std::string, float> load_animation_durations(std::filesystem::path const &path);
    static Source load_from_gltf(std::filesystem::path const &path);

    ModelDefinition(std::size_t mesh_count, std::vector<ModelNode> nodes,
                    std::vector<AnimationClip> animations = {});

    std::span<ModelNode const> nodes() const;
    std::span<AnimationClip const> animations() const;
    std::size_t draw_count() const;

    struct MeshVariant {
        std::vector<bool> visible;
        std::vector<std::size_t> draws;
    };

    MeshVariant const &mesh_variant(std::string_view name) const;
    // Returns the first matching node; names need not be unique.
    std::optional<std::size_t> find_node(std::string_view name) const;
    std::optional<std::size_t> find_animation(std::string_view name) const;

  private:
    std::vector<ModelNode> nodes_;
    std::vector<AnimationClip> animations_;
    std::size_t draw_count_ = 0;
    std::map<std::string, MeshVariant, std::less<>> variants_;
};

struct EmbeddedImage {
    glm::uvec2 extent;
    std::vector<std::uint8_t> rgba;
};

struct EmbeddedMaterial {
    PbrParameters parameters;
    std::optional<std::size_t> base_color;
    std::optional<std::size_t> metallic_roughness;
    std::optional<std::size_t> normal;
    std::optional<std::size_t> emissive;
};

struct EmbeddedMaterials {
    std::vector<std::variant<EmbeddedImage, std::filesystem::path>> images;
    std::vector<EmbeddedMaterial> materials;
    std::vector<std::size_t> mesh_materials;
};

// CPU geometry and shared definition, fully assembled by construction.
class ModelDefinition::Source {
  public:
    Source(std::vector<Vertex> vertices, std::vector<std::uint32_t> indices);

    // Hierarchical models keep authored node transforms.
    Source(std::vector<Mesh> meshes, std::vector<ModelNode> nodes,
           std::vector<AnimationClip> animations = {}, std::vector<SkinnedMesh> skins = {},
           EmbeddedMaterials materials = {});

    std::size_t mesh_count() const;
    ModelDefinition const &definition() const &;
    ModelDefinition definition() &&;
    ModelDefinition definition() const && = delete;

    std::span<Vertex const> vertices(std::size_t mesh_index) const;

    std::span<std::uint32_t const> indices(std::size_t mesh_index) const;

    std::span<SkinnedMesh const> skins() const &;
    std::vector<SkinnedMesh> skins() &&;
    EmbeddedMaterials const &embedded_materials() const &;
    EmbeddedMaterials embedded_materials() &&;

    // A configured character may replace the hierarchy or reorder first-person indices.
    // Transfer the imported storage instead of copying it through that edit.
    struct Parts {
        std::vector<Mesh> meshes;
        std::vector<ModelNode> nodes;
        std::vector<AnimationClip> animations;
        std::vector<SkinnedMesh> skins;
        EmbeddedMaterials materials;
    };

    Parts release() &&;

    // Preprocess before uploading or borrowing the model from any instance.
    void generate_tangents();

  private:
    std::vector<Mesh> meshes_;
    ModelDefinition definition_;
    std::vector<SkinnedMesh> skins_;
    EmbeddedMaterials materials_;
};

} // namespace lc1::scene
