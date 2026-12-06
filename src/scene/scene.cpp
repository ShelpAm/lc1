#include "lc1/scene/scene.hpp"
#include "lc1/error.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <future>
#include <limits>
#include <mutex>
#include <thread>

namespace lc1::scene {
struct Scene::SkinningWorkers {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::vector<std::packaged_task<void()>> jobs;
    // Destroy/join workers before their queue and synchronization objects.
    std::vector<std::jthread> threads;

    explicit SkinningWorkers(unsigned count) : jobs(count)
    {
        threads.reserve(count);
        for (unsigned i = 0; i < count; ++i)
            threads.emplace_back([this, i](std::stop_token stop) {
                for (;;) {
                    std::packaged_task<void()> job;
                    {
                        std::unique_lock lock{mutex};
                        if (!ready.wait(lock, stop, [&] { return jobs[i].valid(); }))
                            return;
                        job = std::move(jobs[i]);
                    }
                    job();
                }
            });
    }

    void run(std::function<void()> const &deform)
    {
        std::vector<std::packaged_task<void()>> batch;
        std::vector<std::future<void>> results;
        batch.reserve(threads.size() + 1);
        results.reserve(threads.size() + 1);
        // Finish all potentially throwing allocations before publishing borrowed work.
        for (std::size_t i = 0; i <= threads.size(); ++i) {
            batch.emplace_back(deform);
            results.push_back(batch.back().get_future());
        }
        {
            std::lock_guard lock{mutex};
            for (std::size_t i = 0; i < threads.size(); ++i)
                jobs[i] = std::move(batch[i]);
        }
        ready.notify_all();
        batch.back()();
        // Join the whole batch before propagating any worker's exception.
        for (auto &result : results)
            result.wait();
        for (auto &result : results)
            result.get();
    }
};

Scene::Scene() = default;
Scene::~Scene() = default;
Scene::Scene(Scene &&) noexcept = default;
Scene &Scene::operator=(Scene &&) noexcept = default;

namespace {
template <typename Collection, typename T> void remove_owned(Collection &entries, T const *entry)
{
    auto const found = entries.find(entry);
    if (found == entries.end())
        fail("object does not belong to this scene");
    entries.erase(found);
}
} // namespace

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

Model *Scene::add_model(Model model)
{
    if (!model.model || &model.pose.model() != &model.model->definition())
        fail("scene model pose does not match its GPU model");
    if (!model.material && !model.model->has_embedded_materials())
        fail("scene model requires a material");
    if (!model.view_hidden_nodes.empty() &&
        model.view_hidden_nodes.size() != model.pose.model().nodes().size())
        throw Error("view visibility mask must match the model nodes");
    auto owned = std::make_unique<ModelEntry>(ModelEntry{.model = std::move(model)});
    auto *pointer = &owned->model;
    models_.emplace(pointer, std::move(owned));
    return pointer;
}

void Scene::remove_model(Model const *model)
{
    remove_owned(models_, model);
}

void Scene::update_animations(float delta_seconds)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        fail("scene animation delta must be finite and nonnegative");
    for (auto const &[pointer, model] : models_)
        model->model.pose.update_animation(delta_seconds);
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
    struct PreparedModel {
        ModelEntry *entry;
        std::vector<glm::mat4> matrices;
        std::vector<SkinResult> vertices;
    };

    struct SkinWork {
        PreparedModel *model;
        std::size_t index;
    };

    std::vector<PreparedModel> prepared;
    prepared.reserve(models_.size());
    std::vector<SkinWork> work;
    std::size_t vertex_count = 0;
    for (auto const &[pointer, entry] : models_) {
        auto const &model = entry->model;
        if (!model.visible)
            continue;
        if (!model.model || &model.pose.model() != &model.model->definition() ||
            (!model.material && !model.model->has_embedded_materials()))
            throw Error("scene model has invalid resource bindings");
        auto &item =
            prepared.emplace_back(PreparedModel{entry.get(), model.pose.model_matrices(), {}});
        auto const skins = model.model->skins();
        if (!skins.empty() &&
            (entry->skin_source != model.model || entry->skin_matrices != item.matrices)) {
            item.vertices.resize(skins.size());
            for (std::size_t i = 0; i < skins.size(); ++i) {
                work.push_back({&item, i});
                vertex_count += skins[i].vertices.size();
            }
        }
    }
    // Start the largest meshes first so a late heavy mesh does not delay the whole batch.
    std::ranges::sort(work, std::greater{}, [](SkinWork const &item) {
        return item.model->entry->model.model->skins()[item.index].vertices.size();
    });
    std::atomic_size_t next{0};
    auto deform = [&] {
        for (auto i = next.fetch_add(1, std::memory_order_relaxed); i < work.size();
             i = next.fetch_add(1, std::memory_order_relaxed)) {
            auto &item = *work[i].model;
            auto const &model = item.entry->model;
            auto vertices = std::make_shared<std::vector<Vertex> const>(
                model.pose.skin_vertices(model.model->skins()[work[i].index], item.matrices));
            std::array bounds{glm::vec3{std::numeric_limits<float>::max()},
                              glm::vec3{std::numeric_limits<float>::lowest()}};
            bool has_tangents = true;
            for (auto const &vertex : *vertices) {
                bounds[0] = glm::min(bounds[0], vertex.position);
                bounds[1] = glm::max(bounds[1], vertex.position);
                has_tangents = has_tangents && valid_tangent_frame(vertex);
            }
            item.vertices[work[i].index] = {std::move(vertices), bounds, has_tangents};
        }
    };
    // Small previews stay serial; independent meshes share a bounded batch of workers.
    auto const workers = std::min(4U, std::max(1U, std::thread::hardware_concurrency()));
    if (vertex_count >= 32768 && work.size() > 1 && workers > 1) {
        if (!skinning_workers_)
            skinning_workers_ = std::make_unique<SkinningWorkers>(workers - 1);
        skinning_workers_->run(deform);
    }
    else
        deform();

    std::vector<DrawItem> result;
    result.reserve(draw_count());
    for (auto &item : prepared) {
        auto *entry = item.entry;
        auto const *model = &entry->model;
        if (model->visible) {
            auto const &matrices = item.matrices;
            auto const instances = model->pose.mesh_instances(model->world_transform, matrices);
            auto const skins = model->model->skins();
            if (!item.vertices.empty()) {
                // Old draw snapshots retain their immutable results after the pose changes.
                entry->skinned_vertices = std::move(item.vertices);
                entry->skin_matrices = matrices;
                entry->skin_source = model->model;
            }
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
                for (std::size_t skin_index = 0; skin_index < skins.size(); ++skin_index) {
                    auto const &skin = skins[skin_index];
                    if (skin.node == node) {
                        auto const &skin_result = entry->skinned_vertices[skin_index];
                        result.back().skinned_vertices = skin_result.vertices;
                        result.back().skinned_bounds = skin_result.bounds;
                        result.back().skinned_has_tangents = skin_result.has_tangents;
                        result.back().skin_indices = skin.indices;
                        if (model->use_view_indices && !result.back().view_index_count)
                            result.back().view_index_count = skin.view_index_count;
                        break;
                    }
                }
            }
        }
    }
    return result;
}

std::size_t Scene::draw_count() const
{
    std::size_t count = 0;
    for (auto const &[pointer, model] : models_)
        count += model->model.pose.model().draw_count();
    return count;
}

} // namespace lc1::scene
