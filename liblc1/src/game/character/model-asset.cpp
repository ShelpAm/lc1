#include "lc1/error.hpp"
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/utf8-path.hpp"
#include "model-nodes.hpp"

#include <algorithm>
#include <utility>

namespace lc1 {

std::vector<bool> first_person_hidden_nodes(std::span<std::string const> names,
                                            std::span<scene::ModelNode const> nodes)
{
    std::vector<bool> hidden(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i)
        hidden[i] = (nodes[i].parent_index && hidden[*nodes[i].parent_index]) ||
                    std::ranges::find(names, nodes[i].name) != names.end();
    return hidden;
}

scene::ModelDefinition::Source load_configured_model(ModelConfig const &config,
                                                     std::filesystem::path const &asset_root,
                                                     CharacterBody const &body)
{
    return load_model_asset(config.asset(), asset_root, body);
}

scene::ModelDefinition::Source load_model_asset(ModelAssetConfig const &config,
                                                std::filesystem::path const &asset_root,
                                                CharacterBody const &body)
{
    constexpr std::string_view builtin = "builtin:";
    constexpr std::string_view resident = "builtin:resident/";
    auto imported =
        config.path.starts_with(resident)
            ? make_resident_model(std::string_view{config.path}.substr(resident.size()))
        : config.path == "builtin:flashlight" ? make_flashlight_model()
        : config.path == "builtin:torch"      ? make_torch_model()
        : config.path.starts_with(builtin)
            ? make_inventory_model(std::string_view{config.path}.substr(builtin.size()))
        : config.path.empty()
            ? make_character_model(body)
            : scene::ModelDefinition::load_from_file(asset_root / path_from_utf8(config.path));
    auto const &material = config.material;
    auto const parameters = material.parameters();
    auto [meshes, nodes, animations, skins, embedded] = std::move(imported).release();
    for (auto &entry : embedded.materials) {
        if (material.base_color.value())
            entry.parameters.base_color_factor = parameters.base_color_factor;
        if (material.metallic.value())
            entry.parameters.metallic_factor = parameters.metallic_factor;
        if (material.roughness.value())
            entry.parameters.roughness_factor = parameters.roughness_factor;
        if (material.emissive.value())
            entry.parameters.emissive_factor = parameters.emissive_factor;
        if (material.normal_scale.value())
            entry.parameters.normal_scale = parameters.normal_scale;
    }
    if (!config.nodes.empty()) {
        nodes = model_nodes(config.nodes);
        animations = model_animations(config.animations);
    }
    // A parent node applies the configured local transform to the complete imported hierarchy.
    for (auto &node : nodes)
        node.parent_index = node.parent_index ? *node.parent_index + 1 : 0;
    nodes.insert(nodes.begin(), {.name = "Model", .transform = config.transform.transform()});
    for (auto &clip : animations)
        for (auto &channel : clip.channels)
            ++channel.node;
    if (!skins.empty() && !config.nodes.empty())
        throw Error("configured nodes cannot replace a skinned hierarchy");
    for (auto &skin : skins) {
        ++skin.node;
        for (auto &joint : skin.skin.joints)
            ++joint;
    }
    auto const hidden = first_person_hidden_nodes(config.first_person_hidden_nodes, nodes);
    for (auto &skin : skins) {
        std::vector<std::uint32_t> body_indices;
        std::vector<std::uint32_t> head_indices;
        for (std::size_t triangle = 0; triangle < skin.indices.size(); triangle += 3) {
            bool head = false;
            for (std::size_t corner = 0; corner < 3; ++corner) {
                auto const &influence = skin.influences[skin.indices[triangle + corner]];
                float head_weight = 0;
                for (int joint = 0; joint < 4; ++joint)
                    if (hidden[skin.skin.joints[influence.joints[joint]]])
                        head_weight += influence.weights[joint];
                head = head || head_weight >= 0.5F;
            }
            auto &indices = head ? head_indices : body_indices;
            indices.insert(indices.end(), skin.indices.begin() + triangle,
                           skin.indices.begin() + triangle + 3);
        }
        skin.view_index_count = static_cast<std::uint32_t>(body_indices.size());
        body_indices.insert(body_indices.end(), head_indices.begin(), head_indices.end());
        skin.indices = std::move(body_indices);
        meshes[*nodes[skin.node].mesh_index] = scene::Mesh{skin.vertices, skin.indices};
    }
    scene::ModelDefinition::Source model{std::move(meshes), std::move(nodes), std::move(animations),
                                         std::move(skins), std::move(embedded)};
    if (!material.normal_texture.value().empty())
        model.generate_tangents();
    return model;
}

} // namespace lc1
