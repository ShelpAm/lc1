#include "lc1/scene/model-definition.hpp"
#include "lc1/error.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace lc1::scene {

ModelDefinition::ModelDefinition(std::size_t mesh_count, std::vector<ModelNode> nodes,
                                 std::vector<AnimationClip> animations)
    : nodes_(std::move(nodes)), animations_(std::move(animations))
{
    for (auto const &[index, node] : std::views::zip(std::views::iota(std::size_t{0}), nodes_)) {
        if (node.parent_index && *node.parent_index >= index)
            throw Error("model parent must precede its child");
        if (node.alternate_mesh_index && !node.mesh_index)
            throw Error("alternate mesh requires a default mesh");
        if (!node.mesh_indices_in_range(mesh_count))
            throw Error("model node mesh index is out of range");
        draw_count_ += node.mesh_index && node.mesh_variants.empty();
        node.transform.matrix();
        for (auto const &name : node.mesh_variants)
            variants_.try_emplace(name);
    }
    for (auto &[name, variant] : variants_) {
        for (auto const &node : nodes_) {
            bool const visible =
                node.mesh_index &&
                (node.mesh_variants.empty() || std::ranges::contains(node.mesh_variants, name));
            if (visible)
                variant.draws.push_back(variant.visible.size());
            variant.visible.push_back(visible);
        }
        draw_count_ = std::max(draw_count_, variant.draws.size());
    }
    for (auto const &animation : animations_)
        animation.validate(nodes_.size());
}

ModelDefinition::MeshVariant const &ModelDefinition::mesh_variant(std::string_view name) const
{
    auto const found = variants_.find(name);
    if (found == variants_.end())
        throw Error("unknown mesh variant '{}'", name);
    return found->second;
}

std::span<ModelNode const> ModelDefinition::nodes() const
{
    return nodes_;
}

std::span<AnimationClip const> ModelDefinition::animations() const
{
    return animations_;
}

std::size_t ModelDefinition::draw_count() const
{
    return draw_count_;
}

std::optional<std::size_t> ModelDefinition::find_node(std::string_view name) const
{
    auto const found = std::ranges::find(nodes_, name, &ModelNode::name);
    if (found == nodes_.end())
        return std::nullopt;
    return static_cast<std::size_t>(found - nodes_.begin());
}

std::optional<std::size_t> ModelDefinition::find_animation(std::string_view name) const
{
    auto const found = std::ranges::find(animations_, name, &AnimationClip::name);
    if (found == animations_.end())
        return std::nullopt;
    return static_cast<std::size_t>(found - animations_.begin());
}

} // namespace lc1::scene
