#include "lc1/scene/scene.hpp"
#include "lc1/error.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"

#include <cmath>

namespace lc1::scene {
namespace {
template <typename Collection, typename T> void remove_owned(Collection &entries, T const *entry)
{
    auto const found = entries.find(entry);
    if (found == entries.end())
        fail("object does not belong to this scene");
    entries.erase(found);
}
} // namespace

ModelDefinition const &SceneModel::definition(GpuModel const *model)
{
    if (!model)
        fail("scene model requires a GPU model");
    return model->definition();
}

glm::mat4 SceneModel::node_world_matrix(std::size_t node) const
{
    return pose.node_world_matrix(node, world_transform);
}

void Scene::set_diffuse_gi(std::optional<DiffuseGi> settings)
{
    if (settings) {
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(settings->center[axis]) ||
                !std::isfinite(settings->sky_radiance[axis]) || settings->sky_radiance[axis] < 0)
                fail("diffuse GI requires a finite center and finite nonnegative sky radiance");
    }
    diffuse_gi_ = settings;
}

std::optional<DiffuseGi> const &Scene::diffuse_gi() const
{
    return diffuse_gi_;
}

void Scene::set_sky(std::optional<Sky> sky)
{
    if (sky) {
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(sky->color[axis]) || sky->color[axis] < 0)
                fail("sky colour must be finite and nonnegative");
    }
    sky_ = sky;
}

std::optional<Sky> const &Scene::sky() const
{
    return sky_;
}

void Scene::set_fog(std::optional<DistanceFog> settings)
{
    if (settings) {
        if (!std::isfinite(settings->start) || !std::isfinite(settings->end) ||
            settings->start < 0 || settings->end <= settings->start)
            fail("fog requires finite distances with 0 <= start < end");
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(settings->radiance[axis]) || settings->radiance[axis] < 0 ||
                settings->radiance[axis] > 65504)
                fail("fog radiance must be finite and inside the nonnegative HDR range");
    }
    fog_ = settings;
}

std::optional<DistanceFog> const &Scene::fog() const
{
    return fog_;
}

SceneLight *Scene::add_light(Light light)
{
    auto owned = std::make_unique<SceneLight>(SceneLight{light});
    auto *pointer = owned.get();
    lights_.emplace(pointer, std::move(owned));
    return pointer;
}

void Scene::remove_light(SceneLight const *light)
{
    remove_owned(lights_, light);
}

SceneModel *Scene::add_model(SceneModel model)
{
    if (!model.model || &model.pose.model() != &model.model->definition())
        fail("scene model pose does not match its GPU model");
    if (!model.material && !model.model->has_embedded_materials())
        fail("scene model requires a material");
    if (!model.view_hidden_nodes.empty() &&
        model.view_hidden_nodes.size() != model.pose.model().nodes().size())
        fail("view visibility mask must match the model nodes");
    auto owned = std::make_unique<SceneModel>(std::move(model));
    auto *pointer = owned.get();
    models_.emplace(pointer, std::move(owned));
    return pointer;
}

void Scene::remove_model(SceneModel const *model)
{
    remove_owned(models_, model);
}

void Scene::update_animations(float delta_seconds)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        fail("scene animation delta must be finite and nonnegative");
    for (auto const &[pointer, model] : models_)
        model->pose.update_animation(delta_seconds);
}

void Scene::set_particles(std::vector<Particle> particles)
{
    for (auto const &particle : particles) {
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(particle.position[axis]) ||
                !std::isfinite(particle.radiance[axis]) || particle.radiance[axis] < 0)
                fail("particle position and radiance must be finite, radiance nonnegative");
        if (!std::isfinite(particle.size.x) || !std::isfinite(particle.size.y) ||
            particle.size.x <= 0 || particle.size.y <= 0 || !std::isfinite(particle.opacity) ||
            particle.opacity < 0 || particle.opacity > 1 || !std::isfinite(particle.rotation))
            fail("particle size must be positive, opacity in [0, 1], and rotation finite");
    }
    particles_ = std::move(particles);
}

std::span<Particle const> Scene::particles() const
{
    return particles_;
}

std::vector<Light> Scene::lights() const
{
    std::vector<Light> result;
    result.reserve(lights_.size());
    for (auto const &[pointer, light] : lights_)
        if (light->enabled)
            result.push_back(light->parameters);
    return result;
}

std::vector<DrawItem> Scene::draws(std::optional<glm::mat4> view_projection) const
{
    std::vector<DrawItem> result;
    result.reserve(draw_count());
    for (auto const &[pointer, model] : models_)
        if (model->visible) {
            if (!model->model || &model->pose.model() != &model->model->definition() ||
                (!model->material && !model->model->has_embedded_materials()))
                fail("scene model has invalid resource bindings");
            auto const matrices = model->pose.model_matrices();
            auto const instances = model->pose.mesh_instances(model->world_transform, matrices);
            bool outside_view = false;
            if (view_projection && model->local_bounds) {
                auto const &[lower, upper] = *model->local_bounds;
                auto const projection = *view_projection * model->world_transform;
                unsigned outside = 0x3f;
                for (unsigned corner = 0; corner < 8 && outside != 0; ++corner) {
                    auto const clip = projection * glm::vec4{corner & 1 ? upper.x : lower.x,
                                                             corner & 2 ? upper.y : lower.y,
                                                             corner & 4 ? upper.z : lower.z, 1};
                    auto const flags = static_cast<unsigned>(clip.x < -clip.w) |
                                       (static_cast<unsigned>(clip.x > clip.w) << 1) |
                                       (static_cast<unsigned>(clip.y < -clip.w) << 2) |
                                       (static_cast<unsigned>(clip.y > clip.w) << 3) |
                                       (static_cast<unsigned>(clip.z < 0) << 4) |
                                       (static_cast<unsigned>(clip.z > clip.w) << 5);
                    outside &= flags;
                }
                outside_view = outside != 0;
            }
            std::size_t draw_index = 0;
            for (std::size_t node = 0; node < model->pose.model().nodes().size(); ++node) {
                if (!model->pose.model().nodes()[node].mesh_index)
                    continue;
                auto const &mesh = instances[draw_index++];
                result.push_back({.mesh = &model->model->meshes()[mesh.mesh],
                                  .material = model->material
                                                  ? model->material
                                                  : &model->model->embedded_material(mesh.mesh),
                                  .model_matrix = mesh.model_matrix,
                                  .casts_shadow = model->casts_shadow,
                                  .depth_bias = model->depth_bias,
                                  .view_index_count =
                                      !model->view_visible || (model->use_view_indices &&
                                                               !model->view_hidden_nodes.empty() &&
                                                               model->view_hidden_nodes[node])
                                          ? std::optional<std::uint32_t>{0}
                                          : std::nullopt,
                                  .outside_view = outside_view});
                for (auto const &skin : model->model->skins())
                    if (skin.node == node) {
                        result.back().skinned_vertices =
                            std::make_shared<std::vector<Vertex> const>(
                                model->pose.skin_vertices(skin, matrices));
                        result.back().skin_indices = skin.indices;
                        if (model->use_view_indices && !result.back().view_index_count)
                            result.back().view_index_count = skin.view_index_count;
                        break;
                    }
            }
        }
    return result;
}

std::size_t Scene::draw_count() const
{
    std::size_t count = 0;
    for (auto const &[pointer, model] : models_)
        count += model->pose.model().draw_count();
    return count;
}

} // namespace lc1::scene
