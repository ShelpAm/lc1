#include "lc1/game/world/item-presentation.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "presentation-yaml.hpp"
#include <algorithm>
#include <limits>
#include <set>

namespace lc1 {
namespace {
struct ItemFile {
    std::uint32_t keyid;
    std::string path;
    rfl::DefaultVal<ModelMaterialConfig> material;
    rfl::DefaultVal<bool> keep_upright{false};
    rfl::DefaultVal<float> preview_yaw_degrees{0};
};

} // namespace

float helmet_scale(float fit_half_width)
{
    return fit_half_width / CharacterBody{}.half_width;
}

CharacterPreview make_preview(std::vector<scene::Model> models, float zoom)
{
    CharacterPreview result;
    auto &preview = result.scene;
    glm::vec3 low{std::numeric_limits<float>::max()};
    glm::vec3 high{std::numeric_limits<float>::lowest()};
    preview.set_sky(scene::Sky{.color = {0, 0, 0}});
    preview.add_light({.direction = glm::normalize(glm::vec3{0.5F, -0.6F, 1}),
                       .color = {1, 0.9F, 0.76F},
                       .intensity = 3});
    preview.add_light({.direction = glm::normalize(glm::vec3{-1, -0.2F, -0.5F}),
                       .color = {0.6F, 0.75F, 1},
                       .intensity = 1.5F});
    for (auto &model : models) {
        model.state.view_visible = true;
        model.state.use_view_indices = false;
        model.state.view_hidden_nodes.clear();
        auto const bounds = model_bounds(model);
        low = glm::min(low, bounds[0]);
        high = glm::max(high, bounds[1]);
        preview.add_model(std::move(model));
    }
    auto const center = (low + high) * 0.5F;
    auto const half = (high - low) * 0.5F;
    constexpr float aspect = 512.0F / 768.0F;
    constexpr float half_fov = glm::radians(45.0F * 0.5F);
    float const distance =
        (std::max(half.y, half.x / aspect) / std::tan(half_fov) + half.z) * 1.12F / zoom;
    result.camera.set_aspect_ratio(aspect);
    result.camera.set_fov_y(45.0F);
    result.camera.set_zfar(std::max(10.F, distance + half.z + 1.F));
    result.camera.set_position(center + glm::vec3{0, 0, -distance});
    result.camera.look_at(center);
    return result;
}

ItemPresentation::ItemPresentation(std::filesystem::path const &path,
                                   WorldDefinitions const &definitions, ModelResources &resources)
{
    auto records = read_presentation_yaml<std::vector<ItemFile>>(path);
    for (auto &record : records) {
        auto const id = record.keyid;
        auto const *resource = game::find_resource(id);
        if (!resource || record.path.empty() || item_models_.contains(id))
            throw Error("{}: unknown, empty or duplicate item model {}", path.string(), id);
        ModelConfig config;
        if (auto const it = definitions.weapons.find(id); it != definitions.weapons.end())
            config = it->second.model_config();
        if (config.path.value().empty()) {
            config.path = std::move(record.path);
            config.material = std::move(record.material);
        }
        auto model = resources.instantiate(config.asset(), {});
        auto const unplaced = model_bounds(model);
        auto const size = unplaced[1] - unplaced[0];
        auto const scale = resource->category == game::ResourceCategory::Equipment
                               ? 1.0F
                               : std::min(2.5F, 0.45F / std::max({size.x, size.y, size.z}));
        if (size.y > std::max(size.x, size.z) && !record.keep_upright.value())
            model.state.world_transform =
                glm::rotate(glm::mat4{1}, glm::half_pi<float>(), glm::vec3{1, 0, 0});
        auto const bounds = model_bounds(model);
        auto const center = (bounds[0] + bounds[1]) * 0.5F;
        auto const ground =
            glm::translate(glm::mat4{1}, glm::vec3{-center.x, -bounds[0].y, -center.z} * scale) *
            glm::scale(model.state.world_transform, glm::vec3{scale});
        model.state.world_transform = glm::mat4{1};
        item_models_.emplace(id, ItemModel{std::move(model), ground,
                                           glm::radians(record.preview_yaw_degrees.value()), size});
    }

    for (auto const *resource : game::resources)
        if (!item_models_.contains(resource->keyid))
            throw Error("{}: missing item model {}", path.string(), resource->keyid);
}

void ItemPresentation::update(scene::Scene &scene, glm::vec3 observer,
                              std::span<DroppedItem const> items)
{
    std::set<DropLocation> visible;
    for (auto const &item : items) {
        if (item.impact.value())
            continue;
        if (glm::distance(observer, item.point()) > 25.0F)
            continue;
        auto const scale =
            item.resource == game::iron_helmet.keyid
                ? helmet_scale(item.fit_half_width.value().value_or(CharacterBody{}.half_width))
                : 1.0F;
        visible.emplace(item.position, item.resource, scale);
    }

    for (auto entry = dropped_models_.begin(); entry != dropped_models_.end();) {
        if (visible.contains(entry->first))
            ++entry;
        else {
            scene.remove_model(entry->second);
            entry = dropped_models_.erase(entry);
        }
    }
    std::optional<std::array<float, 3>> pile;
    unsigned index = 0;
    for (auto const &location : visible) {
        auto const &[position, resource, scale] = location;
        if (pile != position) {
            pile = position;
            index = 0;
        }
        auto const &asset = item_models_.at(resource);
        auto [entry, added] = dropped_models_.try_emplace(location, nullptr);
        if (added)
            entry->second = scene.add_model(asset.model);
        glm::vec3 point{position[0], position[1], position[2]};
        // Different item types at one location share the pickup point without intersecting.
        if (index != 0) {
            auto const angle = static_cast<float>(index) * 2.4F;
            auto const radius = 0.24F * std::sqrt(static_cast<float>(index));
            point += glm::vec3{radius * std::cos(angle), 0, radius * std::sin(angle)};
        }
        entry->second->state.world_transform =
            glm::scale(glm::translate(glm::mat4{1}, point), glm::vec3{scale}) *
            asset.ground_transform;
        ++index;
    }
}

CharacterPreview ItemPresentation::preview(std::uint32_t resource, float yaw, float zoom) const
{
    auto const rotation = glm::rotate(glm::mat4{1}, glm::radians(yaw), glm::vec3{0, 1, 0}) *
                          glm::rotate(glm::mat4{1}, glm::radians(25.0F), glm::vec3{1, 0, 0});
    auto const &item = item_models_.at(resource);
    auto model = item.model;
    model.state.world_transform = glm::rotate(rotation, item.preview_yaw, glm::vec3{0, 1, 0});
    return make_preview({std::move(model)}, zoom);
}
} // namespace lc1
