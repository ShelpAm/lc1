#include "lc1/game/character/model-config.hpp"
#include "lc1/error.hpp"
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/utf8-path.hpp"

#include <rfl/enums.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace lc1 {
namespace {

glm::vec3 vector(std::array<float, 3> const &value)
{
    return {value[0], value[1], value[2]};
}

std::vector<scene::ModelNode> model_nodes(std::span<ModelNodeConfig const> records)
{
    std::vector<scene::ModelNode> nodes;
    for (auto const &node : records)
        nodes.push_back({.name = node.name,
                         .parent_index = node.parent_index.value(),
                         .transform = node.transform.value().transform(),
                         .mesh_index = node.mesh_index.value()});
    return nodes;
}

std::vector<scene::AnimationClip> model_animations(std::span<ModelAnimationConfig const> records)
{
    std::vector<scene::AnimationClip> clips;
    for (auto const &clip : records) {
        scene::AnimationClip result{.name = clip.name, .channels = {}};
        for (auto const &channel : clip.channels) {
            scene::AnimationChannel converted{.node = channel.node,
                                              .path = channel.path,
                                              .interpolation = channel.interpolation.value(),
                                              .times = channel.times,
                                              .values = {}};
            if (channel.path == scene::AnimationChannel::Path::Rotation) {
                std::vector<glm::quat> values;
                for (auto const &value : channel.values) {
                    if (!std::ranges::all_of(value, [](float v) { return std::isfinite(v); }))
                        throw Error("model animation rotation must be finite");
                    values.emplace_back(glm::radians(vector(value)));
                }
                converted.values = std::move(values);
            }
            else {
                std::vector<glm::vec3> values;
                for (auto const &value : channel.values)
                    values.push_back(vector(value));
                converted.values = std::move(values);
            }
            result.channels.push_back(std::move(converted));
        }
        clips.push_back(std::move(result));
    }
    return clips;
}

} // namespace

scene::NodeTransform ModelTransformConfig::transform() const
{
    if (!std::ranges::all_of(rotation_degrees.value(), [](float v) { return std::isfinite(v); }))
        throw Error("model rotation must be finite");
    return {.translation = vector(translation.value()),
            .rotation = glm::quat{glm::radians(vector(rotation_degrees.value()))},
            .scale = vector(scale.value())};
}

bool ModelTransformConfig::operator==(ModelTransformConfig const &other) const
{
    return translation.value() == other.translation.value() &&
           rotation_degrees.value() == other.rotation_degrees.value() &&
           scale.value() == other.scale.value();
}

bool ModelNodeConfig::operator==(ModelNodeConfig const &other) const
{
    return name == other.name && parent_index.value() == other.parent_index.value() &&
           mesh_index.value() == other.mesh_index.value() &&
           transform.value() == other.transform.value();
}

bool ModelAnimationChannelConfig::operator==(ModelAnimationChannelConfig const &other) const
{
    return node == other.node && path == other.path &&
           interpolation.value() == other.interpolation.value() && times == other.times &&
           values == other.values;
}

MaterialInfo ModelMaterialConfig::material() const
{
    auto const color = base_color.value().value_or(std::array<float, 4>{1, 1, 1, 1});
    return {
        .parameters = {.base_color_factor = {color[0], color[1], color[2], color[3]},
                       .emissive_factor = vector(emissive.value().value_or(std::array<float, 3>{})),
                       .metallic_factor = metallic.value().value_or(0.0F),
                       .roughness_factor = roughness.value().value_or(0.8F),
                       .normal_scale = normal_scale.value().value_or(1.0F)}};
}

bool ModelMaterialConfig::operator==(ModelMaterialConfig const &other) const
{
    return base_color.value() == other.base_color.value() &&
           metallic.value() == other.metallic.value() &&
           roughness.value() == other.roughness.value() &&
           emissive.value() == other.emissive.value() &&
           normal_scale.value() == other.normal_scale.value() &&
           base_color_texture.value() == other.base_color_texture.value() &&
           metallic_roughness_texture.value() == other.metallic_roughness_texture.value() &&
           normal_texture.value() == other.normal_texture.value() &&
           emissive_texture.value() == other.emissive_texture.value();
}

ModelAssetConfig ModelConfig::asset() const
{
    return {path.value(),  transform.value(),  material.value(),
            nodes.value(), animations.value(), first_person_hidden_nodes.value()};
}

bool ModelConfig::operator==(ModelConfig const &other) const
{
    return asset() == other.asset() && motion_profile.value() == other.motion_profile.value() &&
           eyes.value() == other.eyes.value() && eyes_offset.value() == other.eyes_offset.value() &&
           weapon_mount.value() == other.weapon_mount.value() &&
           idle_animation.value() == other.idle_animation.value() &&
           action_animation.value() == other.action_animation.value() &&
           move_animation.value() == other.move_animation.value() &&
           run_animation.value() == other.run_animation.value() &&
           attack_animation.value() == other.attack_animation.value() &&
           death_animation.value() == other.death_animation.value() &&
           crouch_animation.value() == other.crouch_animation.value() &&
           animation_bindings.value() == other.animation_bindings.value();
}

std::string ModelConfig::animation_name(CharacterAnimation action) const
{
    auto const &bindings = animation_bindings.value();
    if (auto const found = bindings.find(rfl::enum_to_string(action)); found != bindings.end())
        return found->second;

    using enum CharacterAnimation;
    switch (action) {
    case Idle:
        return idle_animation.value();
    case Walk:
        return move_animation.value();
    case Sprint:
        return run_animation.value();
    case Attack:
        return attack_animation.value();
    case Death:
        return death_animation.value();
    case Action:
        return action_animation.value();
    default:
        return {};
    }
}

void validate_model_config(ModelConfig const &config)
{
    auto const &material = config.material.value();
    for (auto const &name : {config.path.value(), material.base_color_texture.value(),
                             material.metallic_roughness_texture.value(),
                             material.normal_texture.value(), material.emissive_texture.value()}) {
        auto const path = path_from_utf8(name).lexically_normal();
        if (path.is_absolute() || (!path.empty() && *path.begin() == ".."))
            throw Error("model asset path must stay relative to the asset root: {}", name);
    }
    for (auto const &[name, clip] : config.animation_bindings.value()) {
        auto const action = rfl::string_to_enum<CharacterAnimation>(name);
        if (!action || *action == CharacterAnimation::Count || clip.empty())
            throw Error("invalid character animation binding: {} -> {}", name, clip);
    }
    config.transform.value().transform().matrix();
    config.eyes_offset.value().transform().matrix();
    validate_material(material.material());
    auto nodes = model_nodes(config.nodes.value());
    if (!nodes.empty()) {
        std::size_t mesh_count = 0;
        for (auto const &node : nodes)
            if (node.mesh_index) {
                if (*node.mesh_index == std::numeric_limits<std::size_t>::max())
                    throw Error("invalid model mesh index");
                mesh_count = std::max(mesh_count, *node.mesh_index + 1);
            }
        // The imported mesh count is checked when its geometry is loaded.
        scene::ModelDefinition{mesh_count, std::move(nodes),
                               model_animations(config.animations.value())};
    }
    else if (!config.animations.value().empty())
        throw Error("configured animations require explicit model nodes");
}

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
    auto const parameters = material.material().parameters;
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
