#include "lc1/game/world/model-resources.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "lc1/image.hpp"
#include "lc1/utf8-path.hpp"
#include <algorithm>
#include <chrono>
#include <limits>
#include <spdlog/spdlog.h>
#include <utility>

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

struct ModelResources::Upload {
    UploadCommands transfer;
    Textures textures;
    std::vector<std::unique_ptr<Asset>> assets;

    explicit Upload(Device const &device) : transfer(device) {}
};

ModelResources::ModelResources(Device const &device, std::filesystem::path const &asset_root,
                               CharacterSnapshot const *player)
    : device_(&device), asset_root_(asset_root)
{
    if (player) {
        assets_.push_back(prepare({}, {}, textures_, nullptr));
        auto const config = player->model->asset();
        if (!find(config, player->base_body))
            assets_.push_back(prepare(config, player->base_body, textures_, nullptr));
    }
}

ModelResources::~ModelResources()
{
    if (submitted_)
        (void)device_->raii().waitForFences(*submitted_->transfer.fence, vk::True,
                                            std::numeric_limits<std::uint64_t>::max());
    // job_ joins before destruction of the device borrow, root and cached textures.
}

void ModelResources::stream()
{
    if (submitted_) {
        if (submitted_->transfer.fence.getStatus() == vk::Result::eNotReady)
            return;
        for (auto &texture : submitted_->textures.owned)
            textures_.owned.push_back(std::move(texture));
        textures_.lookup.merge(submitted_->textures.lookup);
        for (auto &asset : submitted_->assets)
            assets_.push_back(std::move(asset));
        submitted_.reset();
    }
    if (job_.valid()) {
        if (job_.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
            return;
        auto ready = job_.get();
        ready->transfer.submit(*device_);
        submitted_ = std::move(ready);
        return;
    }
    if (requests_.empty())
        return;

    // Workers borrow immutable textures only. Never access the live cache or queue.
    job_ = std::async(std::launch::async, [this, requests = std::exchange(requests_, {}),
                                           cached = textures_.lookup]() mutable {
        auto upload = std::make_unique<Upload>(*device_);
        upload->textures.lookup = std::move(cached);
        auto batch = upload->transfer.begin();
        for (auto const &request : requests)
            upload->assets.push_back(
                prepare(request.config, request.body, upload->textures, &batch));
        batch.commands.end();
        return upload;
    });
}

bool ModelResources::request(CharacterSnapshot const &character, float distance)
{
    auto config = character.model->asset();
    if (find(config, character.base_body))
        return true;
    if (job_.valid() || submitted_)
        return false;

    // Keep only the closest distinct requests. Reconsider the current view each batch.
    constexpr std::size_t batch_size = 4;
    auto const existing = std::ranges::find_if(requests_, [&](auto const &request) {
        return request.config == config &&
               (!config.path.empty() || request.body == character.base_body);
    });
    if (existing != requests_.end())
        existing->distance = std::min(existing->distance, distance);
    else if (requests_.size() < batch_size)
        requests_.push_back({std::move(config), character.base_body, distance});
    else {
        auto farthest = std::ranges::max_element(requests_, {}, &Request::distance);
        if (distance < farthest->distance)
            *farthest = {std::move(config), character.base_body, distance};
    }
    return false;
}

ModelResources::Asset::Asset(Device const &device, ModelAssetConfig const &config,
                             CharacterBody const &body, MaterialInfo const &material,
                             std::filesystem::path const &root, UploadBatch *batch)
    : config(config), body(body),
      model(device, load_model_asset(config, root, body), material, batch), material(material)
{
}

scene::Model ModelResources::instantiate(ModelAssetConfig const &config, CharacterBody const &body)
{
    auto const *asset = find(config, body);
    if (!asset)
        asset = assets_.emplace_back(prepare(config, body, textures_, nullptr)).get();
    return {.asset = &asset->model,
            .material = asset->model.has_embedded_materials() ? nullptr : &asset->material};
}

ModelResources::Asset const *ModelResources::find(ModelAssetConfig const &config,
                                                  CharacterBody const &body) const
{
    auto const found = std::ranges::find_if(assets_, [&](auto const &entry) {
        return entry->config == config && (!config.path.empty() || entry->body == body);
    });
    return found == assets_.end() ? nullptr : found->get();
}

std::unique_ptr<ModelResources::Asset> ModelResources::prepare(ModelAssetConfig const &config,
                                                               CharacterBody const &body,
                                                               Textures &textures,
                                                               UploadBatch *batch) const
{
    auto const &device = *device_;
    auto const started = std::chrono::steady_clock::now();
    spdlog::debug("[model] loading asset_root={} path={} body_height={}", asset_root_.string(),
                  config.path.empty() ? "<procedural>" : config.path, body.height);
    auto const &configured = config.material;
    MaterialInfo material{.parameters = configured.parameters()};
    auto const load_texture = [&](std::string const &path,
                                  TextureColorSpace space) -> MaterialTexture {
        if (path.empty())
            return {};
        auto const key = std::pair{path_from_utf8(path).lexically_normal(), space};
        if (auto it = textures.lookup.find(key); it != textures.lookup.end())
            return {.texture = it->second};
        auto texture = std::make_unique<GpuTexture>(
            device, Image::load_from_file(asset_root_ / key.first), space, batch);
        auto const *ptr = textures.owned.emplace_back(std::move(texture)).get();
        textures.lookup.emplace(key, ptr);
        return {.texture = ptr};
    };
    material.base_color =
        load_texture(configured.base_color_texture.value(), TextureColorSpace::Srgb);
    material.metallic_roughness =
        load_texture(configured.metallic_roughness_texture.value(), TextureColorSpace::Linear);
    material.normal = load_texture(configured.normal_texture.value(), TextureColorSpace::Linear);
    material.emissive = load_texture(configured.emissive_texture.value(), TextureColorSpace::Srgb);
    auto asset = std::make_unique<Asset>(device, config, body, material, asset_root_, batch);
    spdlog::debug("[model] prepared path={} meshes={} elapsed_ms={}",
                  config.path.empty() ? "<procedural>" : config.path, asset->model.meshes().size(),
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - started)
                      .count());
    return asset;
}
} // namespace lc1
