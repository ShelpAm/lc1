#pragma once

#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/skin.hpp"

#include <array>
#include <optional>

namespace lc1::scene {

struct AnimationPlayback {
    std::size_t animation = 0;
    double time = 0.0;
    bool looping = true;
    float rate = 1;
};

struct MeshPlacement {
    std::size_t mesh;
    glm::mat4 model_matrix;
};

class ModelState {
  public:
    // Required non-null borrow. ModelDefinition must remain alive, unmoved and unchanged while
    // borrowed.
    explicit ModelState(ModelDefinition const &definition);

    ModelState(ModelDefinition &&) = delete;
    ModelState(ModelDefinition const &&) = delete;

    ModelDefinition const &definition() const;

    glm::mat4 world_transform{1.0F};
    bool casts_shadow = true;
    bool depth_bias = false;
    bool visible = true;

    void select_mesh_variant(std::string_view name) { variant_ = &definition_->mesh_variant(name); }

    auto mesh_variant() const { return variant_; }

    bool use_alternate_meshes = false;
    // Selects a set of whole nodes, independently of rigid mesh substitutions.
    bool use_alternate_layer = false;
    // View-only controls; retained draws still participate in shadows and GI.
    bool view_visible = true;
    bool use_view_indices = false;
    std::vector<bool> view_hidden_nodes{};
    std::optional<std::array<glm::vec3, 2>> local_bounds{};

    std::span<NodeTransform const> local_transforms() const;

    void set_local_transform(std::size_t node_index, NodeTransform const &transform);

    // Resetting the pose also stops playback. Playing another clip starts from its default pose.
    void reset_pose();
    void play_animation(std::size_t animation, bool looping, float start_seconds = 0);
    void set_playback_rate(float rate);
    void update_animation(float delta_seconds);
    // Sample only the clip's channels on the current pose, preserving playback.
    void overlay_animation(std::size_t animation, float time_seconds, float weight = 1);
    // Blend a second clip into the sampled pose at the same normalized phase.
    void blend_animation(std::size_t animation, float weight);
    std::optional<AnimationPlayback> playback() const;
    // Binding must belong to this instance's shared model, which has validated its indices.
    std::vector<Vertex> skin_vertices(SkinnedMesh const &mesh) const;

    // Reuse matrices computed from this pose for all meshes in one draw snapshot.
    std::vector<Vertex> skin_vertices(SkinnedMesh const &mesh,
                                      std::span<glm::mat4 const> matrices) const;

    static std::vector<glm::mat4x3> skin_palette(SkinnedMesh const &mesh,
                                                 std::span<glm::mat4 const> matrices);
    static glm::mat4x3 skin_transform(VertexInfluences const &influence,
                                      std::span<glm::mat4x3 const> palette);

    // Model-space matrices exclude placement, so moving an object does not change skinning.
    std::vector<glm::mat4> model_matrices() const;
    // Place a precomputed node matrix with the same checks used for mount queries.
    glm::mat4 compose_world_matrix(glm::mat4 const &local) const;
    // Query any node, including mesh-less mounts.
    glm::mat4 node_world_matrix(std::size_t node) const;
    // Animated orientation in model space, independent of scale along the node hierarchy.
    glm::quat node_rotation(std::size_t node) const;
    std::optional<std::size_t> mesh_index(std::size_t node) const;
    // One entry per mesh-bearing node, including repeated uses of a shared mesh.
    std::vector<MeshPlacement> mesh_placements() const;
    std::vector<MeshPlacement> mesh_placements(std::span<glm::mat4 const> matrices) const;

  private:
    ModelDefinition const *definition_;
    // Optional selection borrowed from the same immutable definition.
    ModelDefinition::MeshVariant const *variant_ = nullptr;
    std::vector<NodeTransform> local_transforms_;
    std::optional<AnimationPlayback> playback_;
};

} // namespace lc1::scene
