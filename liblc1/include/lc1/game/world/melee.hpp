#pragma once
#include <functional>
#include <glm/vec3.hpp>
#include <span>

namespace lc1 {
class Character;
class Continent;
class Terrain;
struct Tree;
struct OreNode;
struct Horse;
struct BuildSite;

// Consume one pending sweep against post-movement world geometry.
// Returns true when a breach requires the collision snapshot to be replaced.
bool resolve_melee(Character &attacker, std::span<Character *const> targets,
                   Continent const &continent, std::span<Tree> trees = {},
                   std::span<OreNode> ore_nodes = {}, Terrain const *terrain = nullptr,
                   std::function<void(Character &, float)> const &on_hit = {},
                   std::span<Horse *const> horses = {},
                   std::function<void(Horse &, float)> const &on_mount = {},
                   std::span<BuildSite> sites = {},
                   std::function<void(glm::vec3)> const &drop_stone = {},
                   std::function<void(BuildSite &)> const &strike = {});
} // namespace lc1
