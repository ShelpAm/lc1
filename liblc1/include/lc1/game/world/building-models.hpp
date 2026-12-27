#pragma once

#include "lc1/game/character/model-config.hpp"
#include "lc1/scene/model.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace lc1 {
class Continent;
class ModelResources;

inline constexpr float landmark_range = 12000;

// Placements borrow shared assets from ModelResources for the whole session.
// IDs match the foundations used for collision, support and saved ruins.
struct BuildingModels {
    std::map<std::uint32_t, scene::Model> buildings;
    std::vector<scene::Model> fortifications;
    std::optional<scene::Model> wheel;

    static BuildingModels load(std::filesystem::path const &path, Continent const &continent,
                               ModelResources &resources);
};

// Static placements and construction sites share one building catalog and PBR atlas.
class BuildingLibrary {
  public:
    explicit BuildingLibrary(std::filesystem::path const &path);
    scene::Model instantiate(std::string const &key, ModelResources &resources) const;
    BuildingModels place(Continent const &continent, ModelResources &resources) const;

  private:
    struct Catalog {
        ModelMaterialConfig material;
        std::map<std::string, std::string> models;
    };

    std::filesystem::path path_;
    Catalog catalog_;
};
} // namespace lc1
