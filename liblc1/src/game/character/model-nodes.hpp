#pragma once

#include "lc1/game/character/model-config.hpp"

namespace lc1 {

// Shared by save validation and client-side asset import.
std::vector<scene::ModelNode> model_nodes(std::span<ModelNodeConfig const> records);
std::vector<scene::AnimationClip> model_animations(std::span<ModelAnimationConfig const> records);

} // namespace lc1
