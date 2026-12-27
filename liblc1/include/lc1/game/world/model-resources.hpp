#pragma once

#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/model-config.hpp"
#include "lc1/scene/model.hpp"
#include <future>
#include <map>
#include <memory>

namespace lc1 {
struct CharacterSnapshot;

std::array<glm::vec3, 2> model_bounds(scene::Model const &model);

// Device outlives the cache. All returned models borrow assets until session teardown.
class ModelResources {
  public:
    ModelResources(Device const &device, std::filesystem::path const &asset_root,
                   CharacterSnapshot const *player = nullptr);
    ~ModelResources();

    // Poll and submit on the render thread only. Visible actors retry until ready.
    void stream();
    bool request(CharacterSnapshot const &character, float distance);
    scene::Model instantiate(ModelAssetConfig const &config, CharacterBody const &body);

    auto const &asset_root() const { return asset_root_; }

    std::size_t size() const { return assets_.size(); }

  private:
    Device const *device_;
    std::filesystem::path asset_root_;

    struct Asset {
        ModelAssetConfig config;
        CharacterBody body;
        scene::GpuModel model;
        MaterialInfo material;

        Asset(Device const &device, ModelAssetConfig const &config, CharacterBody const &body,
              MaterialInfo const &material, std::filesystem::path const &root, UploadBatch *batch);
    };

    struct Textures {
        // Pointers stay valid as ownership moves from an upload into the session.
        std::map<std::pair<std::filesystem::path, TextureColorSpace>, GpuTexture const *> lookup;
        std::vector<std::unique_ptr<GpuTexture>> owned;
    };

    struct Request {
        ModelAssetConfig config;
        CharacterBody body;
        float distance;
    };
    struct Upload;
    Textures textures_;
    std::vector<std::unique_ptr<Asset>> assets_;
    std::vector<Request> requests_;
    std::future<std::unique_ptr<Upload>> job_;
    std::unique_ptr<Upload> submitted_;

    Asset const *find(ModelAssetConfig const &config, CharacterBody const &body) const;
    std::unique_ptr<Asset> prepare(ModelAssetConfig const &config, CharacterBody const &body,
                                   Textures &textures, UploadBatch *batch) const;
};
} // namespace lc1
