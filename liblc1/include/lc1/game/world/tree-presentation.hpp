#pragma once
#include "lc1/game/world/item-presentation.hpp"
#include "lc1/game/world/tree.hpp"

#include <memory>

namespace lc1 {
enum class Understory;

// Placements share the rigid models, their embedded materials and BLAS.
struct ForestLod {
    float distance;
    std::map<TreeSpecies, scene::Model> models;
};

struct ForestModels {
    using Source = std::shared_ptr<scene::ModelDefinition::Source const>;
    std::vector<ForestLod> lods;
    // Only CPU geometry is needed to bake the distant groves on the worker.
    std::map<TreeSpecies, Source> batches;
    std::map<Understory, scene::Model> understory;
};

struct TreeModels {
    struct Variant {
        std::string model;
        std::vector<std::string> forest_lods;
        std::string forest_batch;
    };

    std::map<TreeSpecies, Variant> species;
    std::map<Understory, std::string> understory;
    std::vector<std::string> standing;
    std::string falling;
    std::string stump;
    std::array<std::string, 3> sections;
    std::string animation;
    std::string pivot;
    std::vector<float> distances;

    static TreeModels load(std::filesystem::path const &path);
    ForestModels forest(ModelResources &resources) const;
};

// Scene owns every placement and outlives this component.
class TreePresentation {
  public:
    TreePresentation(TreeModels const &config, std::span<Tree const> trees, scene::Scene &scene,
                     ModelResources &resources, ItemPresentation const &items);
    void update(std::span<Tree const> trees);

  private:
    // Stable variant names are borrowed for the lifetime of the presentation.
    TreeModels const *config_;
    // Required borrows, all outlive this presentation.
    scene::Scene *scene_;
    ModelResources *resources_;
    ItemPresentation const *items_;

    struct Part {
        scene::Model *model = nullptr;
        std::string const *variant = nullptr;
        std::size_t animation = 0;
        std::size_t pivot = 0;
    };

    struct Instance {
        Part trunk;
        std::array<Part, 3> sections;
        std::array<scene::Model *, 3> logs;
    };

    std::map<std::uint32_t, Instance> instances_;
};
} // namespace lc1
