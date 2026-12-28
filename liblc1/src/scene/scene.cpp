#include "lc1/scene/scene.hpp"
#include "lc1/error.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"

#include "../batch-workers.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <thread>

namespace lc1::scene {
Scene::Scene() = default;
Scene::~Scene() = default;
Scene::Scene(Scene &&) noexcept = default;
Scene &Scene::operator=(Scene &&) noexcept = default;

namespace {
template <typename Collection, typename T> void remove_owned(Collection &entries, T const *entry)
{
    auto const found = entries.find(entry);
    if (found == entries.end())
        throw Error("object does not belong to this scene");
    entries.erase(found);
}
} // namespace

void Scene::set_diffuse_gi(std::optional<DiffuseGi> settings)
{
    if (settings) {
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(settings->center[axis]) ||
                !std::isfinite(settings->sky_radiance[axis]) || settings->sky_radiance[axis] < 0)
                throw Error(
                    "diffuse GI requires a finite center and finite nonnegative sky radiance");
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
                throw Error("sky colour must be finite and nonnegative");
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
            throw Error("fog requires finite distances with 0 <= start < end");
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(settings->radiance[axis]) || settings->radiance[axis] < 0 ||
                settings->radiance[axis] > 65504)
                throw Error("fog radiance must be finite and inside the nonnegative HDR range");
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
    if (!model.asset || &model.state.definition() != &model.asset->definition())
        throw Error("scene model pose does not match its GPU model");
    if (!model.material && !model.asset->has_embedded_materials())
        throw Error("scene model requires a material");
    if (!model.state.view_hidden_nodes.empty() &&
        model.state.view_hidden_nodes.size() != model.state.definition().nodes().size())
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
        throw Error("scene animation delta must be finite and nonnegative");
    for (auto const &[pointer, entry] : models_)
        entry->model.state.update_animation(delta_seconds);
}

void Scene::set_particles(std::vector<Particle> particles)
{
    for (auto const &particle : particles) {
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(particle.position[axis]) ||
                !std::isfinite(particle.radiance[axis]) || particle.radiance[axis] < 0)
                throw Error("particle position and radiance must be finite, radiance nonnegative");
        if (!std::isfinite(particle.size.x) || !std::isfinite(particle.size.y) ||
            particle.size.x <= 0 || particle.size.y <= 0 || !std::isfinite(particle.opacity) ||
            particle.opacity < 0 || particle.opacity > 1 || !std::isfinite(particle.rotation))
            throw Error("particle size must be positive, opacity in [0, 1], and rotation finite");
    }
    particles_ = std::move(particles);
}

std::span<Particle const> Scene::particles() const
{
    return particles_;
}

void Scene::set_fires(std::vector<Fire> fires, double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0)
        throw Error("fire time must be finite and nonnegative");
    for (auto const &fire : fires)
        if (!std::isfinite(fire.position.x) || !std::isfinite(fire.position.y) ||
            !std::isfinite(fire.position.z) || !std::isfinite(fire.yaw))
            throw Error("fire transform must be finite");
    fires_ = std::move(fires);
    fire_seconds_ = seconds;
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

namespace {
unsigned outside_planes(glm::mat4 const &projection, std::array<glm::vec3, 2> const &bounds)
{
    auto const &[lower, upper] = bounds;
    unsigned outside = 0x3f;
    for (unsigned corner = 0; corner < 8 && outside != 0; ++corner) {
        auto const clip =
            projection * glm::vec4{corner & 1 ? upper.x : lower.x, corner & 2 ? upper.y : lower.y,
                                   corner & 4 ? upper.z : lower.z, 1};
        auto const flags = static_cast<unsigned>(clip.x < -clip.w) |
                           (static_cast<unsigned>(clip.x > clip.w) << 1) |
                           (static_cast<unsigned>(clip.y < -clip.w) << 2) |
                           (static_cast<unsigned>(clip.y > clip.w) << 3) |
                           (static_cast<unsigned>(clip.z < 0) << 4) |
                           (static_cast<unsigned>(clip.z > clip.w) << 5);
        outside &= flags;
    }

    return outside;
}

bool outside_bounds(glm::mat4 const &projection, Model const &model)
{
    return model.state.local_bounds &&
           outside_planes(projection * model.state.world_transform, *model.state.local_bounds) != 0;
}
} // namespace

std::optional<std::array<glm::vec3, 2>>
Scene::visible_water_bounds(glm::mat4 const &view, glm::mat4 const &view_projection) const
{
    std::optional<std::array<glm::vec3, 2>> bounds;
    for (auto const &[pointer, entry] : models_) {
        auto const &model = entry->model;
        auto const &state = model.state;
        if (!model.water.grid || !state.visible || !state.view_visible ||
            outside_bounds(view_projection, model))
            continue;
        // The vertex shader displaces the grid. Without page bounds no caster can be excluded.
        if (!state.local_bounds) {
            constexpr float infinity = std::numeric_limits<float>::infinity();
            return std::array{glm::vec3{-infinity}, glm::vec3{infinity}};
        }
        auto const page = transformed_bounds(view * state.world_transform, *state.local_bounds);
        if (!bounds)
            bounds = page;
        else {
            (*bounds)[0] = glm::min((*bounds)[0], page[0]);
            (*bounds)[1] = glm::max((*bounds)[1], page[1]);
        }
    }
    return bounds;
}

std::vector<DrawItem> Scene::draws(std::optional<glm::mat4> view_projection, bool ray_queries,
                                   Skinning skinning) const
{
    struct PreparedModel {
        ModelEntry *entry;
        std::vector<glm::mat4> matrices;
        std::vector<SkinResult> vertices;
        bool skins_outside = false;
    };

    struct SkinWork {
        PreparedModel *model;
        std::size_t index;
    };

    // The skin owns bind data and topology. Only its mesh node and joints
    // contribute to the palette. Instance placement is applied after skinning.
    struct SkinPose {
        SkinnedMesh const *skin;
        std::span<GpuModel::JointBounds const> joints;
        std::span<glm::mat4 const> matrices;

        bool operator<(SkinPose const &other) const
        {
            if (skin != other.skin)
                return std::less<>{}(skin, other.skin);
            auto compare = [&](std::size_t node) {
                return std::memcmp(&matrices[node], &other.matrices[node], sizeof(glm::mat4));
            };
            if (auto order = compare(skin->node))
                return order < 0;
            for (auto const &joint : joints)
                if (auto order = compare(skin->skin.joints[joint.node]))
                    return order < 0;
            return false;
        }
    };

    std::map<SkinPose, SkinResult *> poses;
    std::vector<std::pair<SkinResult *, SkinResult const *>> shared;
    std::vector<PreparedModel> prepared;
    prepared.reserve(models_.size());
    std::vector<SkinWork> work;
    std::size_t vertex_count = 0;
    std::size_t visible_draws = 0;
    for (auto const &[pointer, entry] : models_) {
        auto const &model = entry->model;
        if (!model.state.visible)
            continue;
        if (!model.asset || &model.state.definition() != &model.asset->definition() ||
            (!model.material && !model.asset->has_embedded_materials()))
            throw Error("scene model has invalid resource bindings");
        auto const *variant = model.state.mesh_variant();
        visible_draws += variant ? variant->draws.size() : model.state.definition().draw_count();
        auto &item = prepared.emplace_back(PreparedModel{entry.get(), {}, {}});
        auto const skins = model.asset->skins();
        // A rigid variant can draw just its selected nodes without evaluating
        // the entire dormant skeleton (e.g. the standing oak's fall rig).
        if (variant && std::ranges::none_of(
                           skins, [&](auto const &skin) { return variant->visible[skin.node]; }))
            continue;
        item.matrices = model.state.model_matrices();
        if (skins.empty())
            continue;
        if (view_projection && (!ray_queries || !model.state.casts_shadow)) {
            // Linear skinning is a convex combination. Cull only when *all*
            // contributing boxes lie beyond the same clip plane.
            auto const projection = *view_projection * model.state.world_transform;
            unsigned outside = 0x3f;
            for (auto const &joint : model.asset->joint_bounds()) {
                outside &= outside_planes(projection * item.matrices[joint.node], joint.bounds);
                if (!outside)
                    break;
            }
            item.skins_outside = outside != 0;
            if (item.skins_outside)
                continue;
        }
        bool const cached = entry->skin_source == model.asset && entry->skin_variant == variant &&
                            entry->skin_matrices == item.matrices && entry->skin_mode == skinning &&
                            entry->alternate_layer == model.state.use_alternate_layer;
        if (!cached)
            item.vertices.resize(skins.size());
        for (std::size_t i = 0; i < skins.size(); ++i) {
            if (!model.state.mesh_index(skins[i].node))
                continue;
            auto const &binding = model.asset->skin_binding(i);
            if (skinning == Skinning::Compute && binding.rigid) {
                auto const &skin = skins[i];
                auto const joint = skin.influences.front().joints[0];
                auto const transform = glm::inverse(item.matrices[skin.node]) *
                                       item.matrices[skin.skin.joints[joint]] *
                                       skin.skin.inverse_bind_matrices[joint];
                // Only proper rotations and uniform scales preserve the interpolated normal
                // and tangent frame and the original raster winding without skinning.
                auto const linear = glm::mat3{transform};
                auto const gram = glm::transpose(linear) * linear;
                auto const scale2 = gram[0][0];
                auto const tolerance = 1e-5F * scale2;
                if (glm::determinant(linear) > 0 && std::abs(gram[1][1] - scale2) <= tolerance &&
                    std::abs(gram[2][2] - scale2) <= tolerance &&
                    std::abs(gram[0][1]) <= tolerance && std::abs(gram[0][2]) <= tolerance &&
                    std::abs(gram[1][2]) <= tolerance)
                    continue;
            }
            auto &result = cached ? entry->skinned_vertices[i] : item.vertices[i];
            auto const [it, inserted] =
                poses.try_emplace(SkinPose{&skins[i], binding.bounds, item.matrices}, &result);
            if (!inserted) {
                shared.emplace_back(&result, it->second);
            }
            else if (!cached) {
                work.push_back({&item, i});
                vertex_count += skins[i].vertices.size();
            }
        }
    }
    // Start the largest meshes first so a late heavy mesh does not delay the whole batch.
    std::ranges::sort(work, std::greater{}, [](SkinWork const &item) {
        return item.model->entry->model.asset->skins()[item.index].vertices.size();
    });
    std::atomic_size_t next{0};
    auto deform = [&] {
        for (auto i = next.fetch_add(1, std::memory_order_relaxed); i < work.size();
             i = next.fetch_add(1, std::memory_order_relaxed)) {
            auto &item = *work[i].model;
            auto const &model = item.entry->model;
            if (skinning == Skinning::Compute) {
                auto const index = work[i].index;
                auto const &skin = model.asset->skins()[index];
                auto const &binding = model.asset->skin_binding(index);
                auto palette = ModelState::skin_palette(skin, item.matrices);
                // Reject singular blends before submission. Only joints cross the bus.
                for (auto const &blend : binding.blends)
                    ModelState::skin_transform(blend, palette);
                // Convex blends lie in the union's AABB. Transform each bind box by
                // its own palette matrix, including reflection and non-uniform scale.
                std::array bounds{glm::vec3{std::numeric_limits<float>::max()},
                                  glm::vec3{std::numeric_limits<float>::lowest()}};
                for (auto const &joint : binding.bounds) {
                    auto const [lo, hi] = transformed_bounds(palette[joint.node], joint.bounds);
                    bounds[0] = glm::min(bounds[0], lo);
                    bounds[1] = glm::max(bounds[1], hi);
                }
                auto const &bind_mesh =
                    binding.alternate_mesh
                        ? *binding.alternate_mesh
                        : model.asset
                              ->meshes()[*model.state.definition().nodes()[skin.node].mesh_index];
                item.vertices[index] = {
                    {},
                    bounds,
                    bind_mesh.has_tangents(),
                    std::make_shared<std::vector<glm::mat4x3> const>(std::move(palette))};
                continue;
            }
            auto vertices = std::make_shared<std::vector<Vertex> const>(
                model.state.skin_vertices(model.asset->skins()[work[i].index], item.matrices));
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
            skinning_workers_ = std::make_unique<BatchWorkers>(workers - 1);
        skinning_workers_->run(deform);
    }
    else
        deform();

    // Publish aliases only after every worker has finished successfully.
    for (auto [target, source] : shared)
        *target = *source;

    std::vector<DrawItem> result;
    result.reserve(visible_draws);
    for (auto &item : prepared) {
        auto *entry = item.entry;
        auto const *model = &entry->model;
        if (model->state.visible) {
            auto const &matrices = item.matrices;
            auto const skins = model->asset->skins();
            if (!item.vertices.empty()) {
                // Old draw snapshots retain their immutable results after the pose changes.
                entry->skinned_vertices = std::move(item.vertices);
                entry->skin_matrices = matrices;
                entry->skin_source = model->asset;
                entry->skin_variant = model->state.mesh_variant();
                entry->skin_mode = skinning;
                entry->alternate_layer = model->state.use_alternate_layer;
            }
            bool const outside_view = view_projection && outside_bounds(*view_projection, *model);
            auto const nodes = model->state.definition().nodes();
            auto const *variant = model->state.mesh_variant();
            auto const count = variant ? variant->draws.size() : nodes.size();
            for (std::size_t i = 0; i < count; ++i) {
                auto const node = variant ? variant->draws[i] : i;
                auto const mesh = model->state.mesh_index(node);
                if (!mesh)
                    continue;
                result.push_back(
                    {.mesh = &model->asset->meshes()[*mesh],
                     .material = model->material ? model->material
                                                 : &model->asset->embedded_material(*mesh),
                     .model_matrix = matrices.empty()
                                         ? model->state.node_world_matrix(node)
                                         : model->state.compose_world_matrix(matrices[node]),
                     .casts_shadow = model->state.casts_shadow,
                     .depth_bias = model->state.depth_bias,
                     .view_index_count =
                         !model->state.view_visible || (model->state.use_view_indices &&
                                                        !model->state.view_hidden_nodes.empty() &&
                                                        model->state.view_hidden_nodes[node])
                             ? std::optional<std::uint32_t>{0}
                             : std::nullopt,
                     .outside_view = outside_view,
                     .water = model->water});
                for (std::size_t skin_index = 0; skin_index < skins.size(); ++skin_index) {
                    auto const &skin = skins[skin_index];
                    if (skin.node == node) {
                        if (item.skins_outside) {
                            result.back().outside_view = true;
                            break;
                        }
                        auto const &skin_result = entry->skinned_vertices[skin_index];
                        if (!skin_result.vertices && !skin_result.palette) {
                            // The entire primitive follows one joint. The mesh node cancels
                            // against its inverse in the skin palette.
                            auto const joint = skin.influences.front().joints[0];
                            result.back().model_matrix = model->state.world_transform *
                                                         matrices[skin.skin.joints[joint]] *
                                                         skin.skin.inverse_bind_matrices[joint];
                        }
                        result.back().skinned_vertices = skin_result.vertices;
                        result.back().skin_palette = skin_result.palette;
                        if (skin_result.palette) {
                            auto const &binding = model->asset->skin_binding(skin_index);
                            result.back().skin_input = &binding.influences;
                            if (binding.alternate_mesh)
                                result.back().mesh = binding.alternate_mesh.get();
                            result.back().skin_indices = &binding.indices;
                        }
                        result.back().skinned_bounds = skin_result.bounds;
                        result.back().skinned_has_tangents = skin_result.has_tangents;
                        if (model->state.use_view_indices && !result.back().view_index_count)
                            result.back().view_index_count = skin.view_index_count;
                        break;
                    }
                }
                auto &draw = result.back();
                // Water vertices are displaced in the shader. Keep its page bounds.
                // Ray queries still see the complete draw list, including off-camera casters.
                if (view_projection && !draw.outside_view && !draw.water.grid &&
                    draw.view_index_count != 0) {
                    auto const &bounds = (draw.skinned_vertices || draw.skin_palette)
                                             ? draw.skinned_bounds
                                             : draw.mesh->bounds();
                    draw.outside_view =
                        outside_planes(*view_projection * draw.model_matrix, bounds) != 0;
                }
            }
        }
    }
    return result;
}

std::size_t Scene::draw_count() const
{
    std::size_t count = 0;
    for (auto const &[pointer, entry] : models_)
        count += entry->model.state.definition().draw_count();
    return count;
}

} // namespace lc1::scene
