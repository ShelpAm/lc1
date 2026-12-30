#include "lc1/scene/model-state.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lc1::scene {
glm::mat4 ModelState::compose_world_matrix(glm::mat4 const &local) const
{
    auto const matrix = world_transform * local;
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[column][row]))
                throw Error("model node world transform must be finite");
    float const determinant = glm::determinant(glm::mat3{matrix});
    if (!std::isfinite(determinant) || determinant == 0.0F)
        throw Error("model node world transform must be invertible");
    return matrix;
}

namespace {
double playback_time(double time, double duration, bool looping)
{
    if (duration == 0)
        return 0;
    return looping ? std::fmod(time, duration) : std::min(time, duration);
}
} // namespace

ModelState::ModelState(ModelDefinition const &definition) : definition_(&definition)
{
    local_transforms_.reserve(definition.nodes().size());
    for (auto const &node : definition.nodes())
        local_transforms_.push_back(node.transform);
}

ModelDefinition const &ModelState::definition() const
{
    return *definition_;
}

std::span<NodeTransform const> ModelState::local_transforms() const
{
    return local_transforms_;
}

void ModelState::set_local_transform(std::size_t node_index, NodeTransform const &transform)
{
    if (node_index >= local_transforms_.size())
        throw Error("model instance node index is out of range");
    transform.matrix();
    local_transforms_[node_index] = transform;
}

void ModelState::reset_pose()
{
    for (std::size_t i = 0; i < local_transforms_.size(); ++i)
        local_transforms_[i] = definition_->nodes()[i].transform;
    playback_.reset();
}

std::vector<glm::mat4> ModelState::model_matrices() const
{
    std::vector<glm::mat4> matrices;
    matrices.reserve(local_transforms_.size());
    auto const nodes = definition_->nodes();
    for (std::size_t i = 0; i < local_transforms_.size(); ++i) {
        auto matrix = local_transforms_[i].matrix();
        if (auto const parent = nodes[i].parent_index)
            matrix = matrices[*parent] * matrix;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(matrix[column][row]))
                    throw Error("model hierarchy produced a non-finite matrix");
        matrices.push_back(matrix);
    }
    return matrices;
}

void ModelState::play_animation(std::size_t animation, bool looping, float start_seconds)
{
    if (animation >= definition_->animations().size())
        throw Error("model animation index is out of range");
    if (!std::isfinite(start_seconds) || start_seconds < 0.0F)
        throw Error("animation start must be finite and nonnegative");
    auto const &clip = definition_->animations()[animation];
    auto const time = playback_time(start_seconds, clip.duration(), looping);
    std::vector<NodeTransform> pose;
    pose.reserve(definition_->nodes().size());
    for (auto const &node : definition_->nodes())
        pose.push_back(node.transform);
    clip.sample(static_cast<float>(time), pose);
    for (auto const &transform : pose)
        transform.matrix();
    local_transforms_ = std::move(pose);
    playback_ = AnimationPlayback{.animation = animation, .time = time, .looping = looping};
}

void ModelState::set_playback_rate(float rate)
{
    if (!std::isfinite(rate) || rate < 0)
        throw Error("animation rate must be finite and nonnegative");
    if (playback_)
        playback_->rate = rate;
}

void ModelState::update_animation(float delta_seconds)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        throw Error("animation delta must be finite and nonnegative");
    if (!playback_)
        return;
    auto const &clip = definition_->animations()[playback_->animation];
    auto const time =
        playback_time(playback_->time + static_cast<double>(delta_seconds) * playback_->rate,
                      clip.duration(), playback_->looping);
    overlay_animation(playback_->animation, static_cast<float>(time));
    playback_->time = time;
}

void ModelState::overlay_animation(std::size_t animation, float time_seconds, float weight)
{
    auto const clips = definition_->animations();
    if (animation >= clips.size() || !std::isfinite(time_seconds) || time_seconds < 0 ||
        !(weight >= 0 && weight <= 1))
        throw Error("invalid animation overlay");
    auto const &clip = clips[animation];
    auto pose = local_transforms_;
    clip.sample(time_seconds, pose);
    if (weight < 1) {
        // A sparse clip may animate several distinct properties of the same node.
        for (auto const &channel : clip.channels) {
            auto const &a = local_transforms_[channel.node];
            auto &b = pose[channel.node];
            using enum AnimationChannel::Path;
            switch (channel.path) {
            case Translation:
                b.translation = glm::mix(a.translation, b.translation, weight);
                break;
            case Rotation:
                b.rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, weight));
                break;
            case Scale:
                b.scale = glm::mix(a.scale, b.scale, weight);
                break;
            }
        }
    }
    for (auto const &transform : pose)
        transform.matrix();
    local_transforms_ = std::move(pose);
}

void ModelState::blend_animation(std::size_t animation, float weight)
{
    auto const clips = definition_->animations();
    if (!playback_ || animation >= clips.size())
        throw Error("invalid animation blend");
    auto const duration = clips[playback_->animation].duration();
    auto const phase = duration > 0 ? playback_->time / duration : 0;
    overlay_animation(animation, static_cast<float>(phase * clips[animation].duration()), weight);
}

std::vector<Vertex> ModelState::skin_vertices(SkinnedMesh const &mesh) const
{
    return skin_vertices(mesh, model_matrices());
}

std::vector<Vertex> ModelState::skin_vertices(SkinnedMesh const &mesh,
                                              std::span<glm::mat4 const> matrices) const
{
    auto const palette = skin_palette(mesh, matrices);
    auto vertices = mesh.vertices;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto const transform = skin_transform(mesh.influences[i], palette);
        auto &vertex = vertices[i];
        vertex.position = glm::vec3{transform * glm::vec4{vertex.position, 1}};
        auto const linear = glm::mat3{transform};
        // Cofactor columns implement the inverse transpose after normalization.
        glm::mat3 const cofactors{glm::cross(linear[1], linear[2]),
                                  glm::cross(linear[2], linear[0]),
                                  glm::cross(linear[0], linear[1])};
        float const determinant = glm::dot(linear[0], cofactors[0]);
        vertex.normal =
            glm::normalize((cofactors * vertex.normal) * (determinant < 0 ? -1.0F : 1.0F));
        if (vertex.tangent.w != 0) {
            auto tangent = linear * glm::vec3{vertex.tangent};
            tangent = glm::normalize(tangent - vertex.normal * glm::dot(vertex.normal, tangent));
            vertex.tangent = {tangent, vertex.tangent.w * (determinant < 0 ? -1.0F : 1.0F)};
        }
    }
    return vertices;
}

std::vector<glm::mat4x3> ModelState::skin_palette(SkinnedMesh const &mesh,
                                                  std::span<glm::mat4 const> matrices)
{
    auto const inverse_mesh = glm::inverse(matrices[mesh.node]);
    // Only the top three rows contribute to positions, normals and tangents.
    std::vector<glm::mat4x3> palette;
    palette.reserve(mesh.skin.joints.size());
    for (std::size_t i = 0; i < mesh.skin.joints.size(); ++i)
        palette.emplace_back(inverse_mesh * matrices[mesh.skin.joints[i]] *
                             mesh.skin.inverse_bind_matrices[i]);
    return palette;
}

glm::mat4x3 ModelState::skin_transform(VertexInfluences const &influence,
                                       std::span<glm::mat4x3 const> palette)
{
    glm::mat4x3 transform{0};
    for (int j = 0; j < 4; ++j)
        if (influence.weights[j] != 0.0F)
            transform += palette[influence.joints[j]] * influence.weights[j];
    float const determinant = glm::dot(transform[0], glm::cross(transform[1], transform[2]));
    if (!std::isfinite(determinant) || determinant == 0)
        throw Error("skin pose produces a singular vertex transform");
    return transform;
}

std::optional<AnimationPlayback> ModelState::playback() const
{
    return playback_;
}

glm::mat4 ModelState::node_world_matrix(std::size_t node) const
{
    if (node >= local_transforms_.size())
        throw Error("model instance node index is out of range");
    // Preserve model_matrices()'s multiplication order, even for scaled or reflected joints.
    // Very deep imported hierarchies can use the existing iterative evaluator without recursion.
    std::array<std::size_t, 64> chain;
    std::size_t size = 0;
    auto root = node;
    auto const nodes = definition_->nodes();
    while (auto const parent = nodes[root].parent_index) {
        if (size == chain.size())
            return compose_world_matrix(model_matrices()[node]);
        chain[size++] = root;
        root = *parent;
    }
    auto matrix = local_transforms_[root].matrix();
    while (size > 0)
        matrix = matrix * local_transforms_[chain[--size]].matrix();
    return compose_world_matrix(matrix);
}

glm::quat ModelState::node_rotation(std::size_t node) const
{
    if (node >= local_transforms_.size())
        throw Error("model instance node index is out of range");
    auto rotation = glm::normalize(local_transforms_[node].rotation);
    while (auto parent = definition_->nodes()[node].parent_index) {
        node = *parent;
        rotation = glm::normalize(local_transforms_[node].rotation) * rotation;
    }
    return glm::normalize(rotation);
}

std::optional<std::size_t> ModelState::mesh_index(std::size_t node) const
{
    auto const nodes = definition_->nodes();
    if (node >= nodes.size())
        throw Error("model instance node index is out of range");
    auto const &entry = nodes[node];
    if (variant_ ? !variant_->visible[node] : !entry.mesh_variants.empty())
        return std::nullopt;
    if (entry.layer != MeshLayer::Shared &&
        (entry.layer == MeshLayer::Alternate) != use_alternate_layer)
        return std::nullopt;
    return use_alternate_meshes && entry.alternate_mesh_index ? entry.alternate_mesh_index
                                                              : entry.mesh_index;
}

std::vector<MeshPlacement> ModelState::mesh_placements() const
{
    return mesh_placements(model_matrices());
}

std::vector<MeshPlacement> ModelState::mesh_placements(std::span<glm::mat4 const> matrices) const
{
    std::vector<MeshPlacement> instances;
    instances.reserve(definition_->draw_count());
    auto const nodes = definition_->nodes();
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (auto const mesh = mesh_index(i)) {
            instances.push_back(
                MeshPlacement{.mesh = *mesh, .model_matrix = compose_world_matrix(matrices[i])});
        }
    }
    return instances;
}

} // namespace lc1::scene
