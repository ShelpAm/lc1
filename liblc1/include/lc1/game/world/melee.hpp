#pragma once
#include <functional>
#include <span>

namespace lc1 {
class Character;
class Continent;
class Terrain;
struct Tree;
struct OreNode;
struct Horse;

// Consume one pending sweep against post-movement world geometry.
void resolve_melee(Character &attacker, std::span<Character *const> targets,
                   Continent const &continent, std::span<Tree> trees = {},
                   std::span<OreNode> ore_nodes = {}, Terrain const *terrain = nullptr,
                   std::function<void(Character &, float)> const &on_hit = {},
                   std::span<Horse *const> horses = {},
                   std::function<void(Horse &, float)> const &on_mount = {});
} // namespace lc1
