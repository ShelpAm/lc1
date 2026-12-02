#include "lc1/scene/model-instance.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lc1::scene {
namespace {
glm::mat4 compose_world_matrix(glm::mat4 const &world, glm::mat4 const &local)
{
    auto const matrix = world * local;
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[column][row]))
                fail("model node world transform must be finite");
    float const determinant = glm::determinant(glm::mat3{matrix});
    if (!std::isfinite(determinant) || determinant == 0.0F)
        fail("model node world transform must be invertible");
    return matrix;
}
} // namespace

ModelInstance::ModelInstance(ModelDefinition const &model) : model_(&model)
{
    for (auto const &node : model.nodes())
        local_transforms_.push_back(node.transform);
}

ModelDefinition const &ModelInstance::model() const
{
    return *model_;
}

std::span<NodeTransform const> ModelInstance::local_transforms() const
{
    return local_transforms_;
}

void ModelInstance::set_local_transform(std::size_t node_index, NodeTransform const &transform)
{
    if (node_index >= local_transforms_.size())
        fail("model instance node index is out of range");
    transform.matrix();
    local_transforms_[node_index] = transform;
}

void ModelInstance::reset_pose()
{
    for (std::size_t i = 0; i < local_transforms_.size(); ++i)
        local_transforms_[i] = model_->nodes()[i].transform;
    playback_.reset();
}

std::vector<glm::mat4> ModelInstance::model_matrices() const
{
    std::vector<glm::mat4> matrices;
    matrices.reserve(local_transforms_.size());
    for (std::size_t i = 0; i < local_transforms_.size(); ++i) {
        auto matrix = local_transforms_[i].matrix();
        if (auto const parent = model_->nodes()[i].parent_index)
            matrix = matrices[*parent] * matrix;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(matrix[column][row]))
                    fail("model hierarchy produced a non-finite matrix");
        matrices.push_back(matrix);
    }
    return matrices;
}

void ModelInstance::play_animation(std::size_t animation, bool looping)
{
    if (animation >= model_->animations().size())
        fail("model animation index is out of range");
    std::vector<NodeTransform> pose;
    pose.reserve(model_->nodes().size());
    for (auto const &node : model_->nodes())
        pose.push_back(node.transform);
    model_->animations()[animation].sample(0.0F, pose);
    for (auto const &transform : pose)
        transform.matrix();
    local_transforms_ = std::move(pose);
    playback_ = AnimationPlayback{.animation = animation, .looping = looping};
}

void ModelInstance::update_animation(float delta_seconds)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        fail("animation delta must be finite and nonnegative");
    if (!playback_)
        return;
    auto const &clip = model_->animations()[playback_->animation];
    double const duration = clip.duration();
    double time = playback_->time + static_cast<double>(delta_seconds);
    if (duration == 0.0)
        time = 0.0;
    else if (playback_->looping)
        time = std::fmod(time, duration);
    else
        time = std::min(time, duration);
    auto pose = local_transforms_;
    clip.sample(static_cast<float>(time), pose);
    for (auto const &transform : pose)
        transform.matrix();
    local_transforms_ = std::move(pose);
    playback_->time = time;
}

std::vector<Vertex> ModelInstance::skin_vertices(SkinnedMesh const &mesh) const
{
    return skin_vertices(mesh, model_matrices());
}

std::vector<Vertex> ModelInstance::skin_vertices(SkinnedMesh const &mesh,
                                                 std::span<glm::mat4 const> matrices) const
{
    auto const inverse_mesh = glm::inverse(matrices[mesh.node]);
    // Only the top three rows contribute to positions, normals and tangents.
    std::vector<glm::mat4x3> palette;
    palette.reserve(mesh.skin.joints.size());
    for (std::size_t i = 0; i < mesh.skin.joints.size(); ++i)
        palette.emplace_back(inverse_mesh * matrices[mesh.skin.joints[i]] *
                             mesh.skin.inverse_bind_matrices[i]);
    auto vertices = mesh.vertices;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        auto const &influence = mesh.influences[i];
        glm::mat4x3 transform{0};
        for (int j = 0; j < 4; ++j)
            if (influence.weights[j] != 0.0F)
                transform += palette[influence.joints[j]] * influence.weights[j];
        auto &vertex = vertices[i];
        vertex.position = glm::vec3{transform * glm::vec4{vertex.position, 1}};
        // Inverse transpose of the blended linear map also handles scaled joints.
        auto const linear = glm::mat3{transform};
        // Cofactor columns serve both determinant and inverse-transpose normal direction.
        // Normalization cancels division by |det|; retain its sign for reflected joints.
        glm::mat3 const cofactors{glm::cross(linear[1], linear[2]),
                                  glm::cross(linear[2], linear[0]),
                                  glm::cross(linear[0], linear[1])};
        float const determinant = glm::dot(linear[0], cofactors[0]);
        if (!std::isfinite(determinant) || determinant == 0)
            fail("skin pose produces a singular vertex transform");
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

std::optional<AnimationPlayback> ModelInstance::playback() const
{
    return playback_;
}

glm::mat4 ModelInstance::node_world_matrix(std::size_t node, glm::mat4 const &world_transform) const
{
    if (node >= local_transforms_.size())
        fail("model instance node index is out of range");
    return compose_world_matrix(world_transform, model_matrices()[node]);
}

glm::quat ModelInstance::node_rotation(std::size_t node) const
{
    if (node >= local_transforms_.size())
        fail("model instance node index is out of range");
    auto rotation = glm::normalize(local_transforms_[node].rotation);
    while (auto parent = model_->nodes()[node].parent_index) {
        node = *parent;
        rotation = glm::normalize(local_transforms_[node].rotation) * rotation;
    }
    return glm::normalize(rotation);
}

std::vector<MeshInstance> ModelInstance::mesh_instances(glm::mat4 const &world_transform) const
{
    return mesh_instances(world_transform, model_matrices());
}

std::vector<MeshInstance> ModelInstance::mesh_instances(glm::mat4 const &world_transform,
                                                        std::span<glm::mat4 const> matrices) const
{
    std::vector<MeshInstance> instances;
    instances.reserve(model_->draw_count());
    for (std::size_t i = 0; i < model_->nodes().size(); ++i) {
        if (auto const mesh = model_->nodes()[i].mesh_index) {
            instances.push_back(MeshInstance{
                .mesh = *mesh, .model_matrix = compose_world_matrix(world_transform, matrices[i])});
        }
    }
    return instances;
}

} // namespace lc1::scene
