#include "lc1/game/world/model-resources.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/image.hpp"
#include "lc1/utf8-path.hpp"
#include <algorithm>
#include <chrono>
#include <limits>
#include <spdlog/spdlog.h>

namespace lc1 {
std::array<glm::vec3, 2> model_bounds(scene::Model const &model)
{
    glm::vec3 low{std::numeric_limits<float>::max()};
    glm::vec3 high{std::numeric_limits<float>::lowest()};
    for (auto const &instance : model.state.mesh_placements()) {
        auto const &bounds = model.asset->meshes()[instance.mesh].bounds();
        for (int corner = 0; corner < 8; ++corner) {
            glm::vec3 const point{bounds[(corner & 1) != 0].x, bounds[(corner & 2) != 0].y,
                                  bounds[(corner & 4) != 0].z};
            auto const world = glm::vec3{instance.model_matrix * glm::vec4{point, 1}};
            low = glm::min(low, world);
            high = glm::max(high, world);
        }
    }
    return {low, high};
}

ModelResources::ModelResources(Device const &device, std::filesystem::path const &asset_root,
                               std::span<CharacterSnapshot const> characters)
    : device_(&device), asset_root_(asset_root)
{
    for (auto const &character : characters) {
        auto config = character.model->asset();
        if (config.path.empty() || config.path.starts_with("builtin:") ||
            std::ranges::find(imports_, config, &Import::config) != imports_.end())
            continue;
        imports_.push_back({std::move(config), character.pose.body, {}});
    }
    start_imports();
}

void ModelResources::start_imports()
{
    // Bound decoded images waiting for upload as well as concurrent imports.
    for (std::size_t i = 0; i < std::min<std::size_t>(4, imports_.size()); ++i) {
        auto &request = imports_[i];
        if (request.source.valid())
            continue;
        request.source = std::async(
            std::launch::async, [config = request.config, root = asset_root_, body = request.body] {
                auto const start = std::chrono::steady_clock::now();
                auto source = load_model_asset(config, root, body);
                spdlog::debug("[model] imported path={} cpu_ms={}", config.path,
                              std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - start)
                                  .count());
                return source;
            });
    }
}

ModelResources::Asset::Asset(Device const &device, scene::ModelDefinition::Source source,
                             ModelAssetConfig const &config, CharacterBody const &body,
                             MaterialInfo const &material)
    : config(config), body(body), model(device, std::move(source), material), material(material)
{
}

scene::Model ModelResources::instantiate(ModelAssetConfig const &config, CharacterBody const &body)
{
    auto const &asset_root = asset_root_;
    auto const &device = *device_;
    auto const instantiate_asset = [](Asset const &asset) {
        return scene::Model{.asset = &asset.model,
                            .material =
                                asset.model.has_embedded_materials() ? nullptr : &asset.material};
    };
    auto const found = std::ranges::find_if(model_resources_, [&](auto const &entry) {
        return entry->config == config &&
               (!config.path.empty() ||
                (entry->body.half_width == body.half_width && entry->body.height == body.height &&
                 entry->body.eye_height == body.eye_height));
    });
    if (found != model_resources_.end())
        return instantiate_asset(**found);

    auto const started = std::chrono::steady_clock::now();
    spdlog::debug("[model] loading asset_root={} path={} body_height={}", asset_root.string(),
                  config.path.empty() ? "<procedural>" : config.path, body.height);
    auto const &configured = config.material;
    MaterialInfo material{.parameters = configured.parameters()};
    auto const load_texture = [&](std::string const &path,
                                  TextureColorSpace space) -> MaterialTexture {
        if (path.empty())
            return {};
        auto const key = std::pair{path_from_utf8(path).lexically_normal(), space};
        auto found = model_textures_.find(key);
        if (found == model_textures_.end())
            found =
                model_textures_
                    .emplace(key, std::make_unique<GpuTexture>(
                                      device, Image::load_from_file(asset_root / key.first), space))
                    .first;
        return {.texture = found->second.get()};
    };
    material.base_color =
        load_texture(configured.base_color_texture.value(), TextureColorSpace::Srgb);
    material.metallic_roughness =
        load_texture(configured.metallic_roughness_texture.value(), TextureColorSpace::Linear);
    material.normal = load_texture(configured.normal_texture.value(), TextureColorSpace::Linear);
    material.emissive = load_texture(configured.emissive_texture.value(), TextureColorSpace::Srgb);
    auto pending = std::ranges::find(imports_, config, &Import::config);
    std::future<scene::ModelDefinition::Source> imported;
    if (pending != imports_.end()) {
        imported = std::move(pending->source);
        imports_.erase(pending);
    }
    auto source = imported.valid() ? imported.get() : load_model_asset(config, asset_root, body);
    if (!imports_.empty())
        start_imports();
    model_resources_.push_back(
        std::make_unique<Asset>(device, std::move(source), config, body, material));
    spdlog::debug("[model] ready path={} meshes={} elapsed_ms={}",
                  config.path.empty() ? "<procedural>" : config.path,
                  model_resources_.back()->model.meshes().size(),
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - started)
                      .count());
    return instantiate_asset(*model_resources_.back());
}
} // namespace lc1
