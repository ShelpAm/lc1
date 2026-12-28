#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "presentation-yaml.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
TreeModels TreeModels::load(std::filesystem::path const &path)
{
    auto config = read_presentation_yaml<TreeModels>(path);
    if (config.species.size() != rfl::get_enumerator_array<TreeSpecies>().size() ||
        config.understory.size() != rfl::get_enumerator_array<Understory>().size())
        throw Error("{}: incomplete vegetation catalog", path.string());
    float limit = 0;
    for (auto distance : config.distances) {
        if (!(distance > limit && std::isfinite(distance)))
            throw Error("{}: forest LOD distances must increase", path.string());
        limit = distance;
    }
    auto require_path = [&](std::string const &name) {
        if (name.empty())
            throw Error("{}: empty vegetation model path", path.string());
    };
    if (config.standing.empty())
        throw Error("{}: missing standing tree variants", path.string());
    for (auto const &[kind, variant] : config.species) {
        if (variant.forest_lods.size() + 1 != config.distances.size())
            throw Error("{}: mismatched LOD distances for {}", path.string(),
                        rfl::enum_to_string(kind));
        require_path(variant.model);
        for (auto const &name : variant.forest_lods)
            require_path(name);
        require_path(variant.forest_batch);
    }
    for (auto const &[kind, name] : config.understory)
        require_path(name);
    return config;
}

ForestModels TreeModels::forest(ModelResources &resources) const
{
    ForestModels result;
    for (auto distance : distances)
        result.lods.push_back({distance, {}});
    auto load = [&](std::string const &path, bool near_tree = false) {
        ModelAssetConfig asset;
        asset.path = path;
        auto model = resources.instantiate(asset, {});
        if (near_tree)
            model.state.select_mesh_variant(standing.front());
        model.state.local_bounds = model_bounds(model);
        return model;
    };
    for (auto const &[kind, variant] : species) {
        for (std::size_t i = 0; i < result.lods.size(); ++i)
            result.lods[i].models.emplace(kind, i == 0 ? load(variant.model, true)
                                                       : load(variant.forest_lods[i - 1]));
        auto source =
            scene::ModelDefinition::load_from_file(resources.asset_root() / variant.forest_batch);
        if (source.mesh_count() != 1 || !source.skins().empty())
            throw Error("forest batch must contain a single static mesh: {}", variant.forest_batch);
        result.batches.emplace(
            kind, std::make_shared<scene::ModelDefinition::Source const>(std::move(source)));
    }
    for (auto const &[kind, path] : understory)
        result.understory.emplace(kind, load(path));
    return result;
}

TreePresentation::TreePresentation(TreeModels const &config, std::span<Tree const> trees,
                                   scene::Scene &scene, ModelResources &resources,
                                   ItemPresentation const &items)
    : config_(&config), scene_(&scene), resources_(&resources), items_(&items)
{
    update(trees);
}

void TreePresentation::update(std::span<Tree const> trees)
{
    for (auto const &tree : trees) {
        auto [it, created] = instances_.try_emplace(tree.keyid);
        auto &models = it->second;
        if (created) {
            auto const diameter = 2 * tree.definition.trunk_radius;
            auto const scale = glm::vec3{Tree::section_length * tree.definition.scale.value(),
                                         diameter, diameter} /
                               items_->extent(game::wood.keyid);
            for (auto &log : models.logs) {
                log = scene_->add_model(items_->model(game::wood.keyid));
                log->state.world_transform = glm::scale(
                    glm::rotate(glm::mat4{1}, tree.definition.yaw.value(), glm::vec3{0, 1, 0}),
                    scale);
            }
        }
        bool const pruned = tree.instance.pruned.value();
        bool const cut = tree.instance.cuts == tree.definition.cuts_required;
        auto const &path = config_->species.at(tree.definition.species.value()).model;
        auto const stage = std::min<std::size_t>(tree.instance.cuts, config_->standing.size() - 1);
        auto show = [&](Part &part, std::string const &variant, bool animated) {
            if (!part.model) {
                ModelAssetConfig asset;
                asset.path = path;
                auto model = resources_->instantiate(asset, {});
                auto const &definition = model.state.definition();
                auto const animation = definition.find_animation(config_->animation);
                auto const pivot = definition.find_node(config_->pivot);
                if (!animation || !pivot)
                    throw Error("{} requires animation '{}' and node '{}'", path,
                                config_->animation, config_->pivot);
                part.animation = *animation;
                part.pivot = *pivot;
                part.model = scene_->add_model(std::move(model));
            }
            if (part.variant != &variant) {
                part.model->state.select_mesh_variant(variant);
                if (!animated && part.model->state.playback())
                    part.model->state.reset_pose();
                part.variant = &variant;
            }
            auto &pose = part.model->state;
            pose.world_transform = tree.transform();
            pose.visible = true;
            if (!animated)
                return;
            pose.play_animation(part.animation, false, tree.instance.fall_time);
            auto transform = pose.local_transforms()[part.pivot];
            auto const &offset = tree.instance.log_offset;
            transform.translation += glm::vec3{offset[0], offset[1], offset[2]};
            pose.set_local_transform(part.pivot, transform);
        };
        show(models.trunk,
             pruned ? config_->stump
             : cut  ? config_->falling
                    : config_->standing[stage],
             pruned || cut);
        for (unsigned i = 0; i < models.logs.size(); ++i) {
            auto const detached = tree.section_detached(i);
            if (pruned && !detached) {
                show(models.sections[i], config_->sections[i], true);
                models.sections[i].model->state.world_transform[3].y +=
                    tree.instance.ground_offsets.value()[i];
            }
            else if (models.sections[i].model)
                models.sections[i].model->state.visible = false;
            auto &log = models.logs[i]->state;
            log.visible = detached && !tree.instance.collected.value()[i];
            log.world_transform[3] = glm::vec4{tree.section_position(i), 1};
        }
    }
}
} // namespace lc1
