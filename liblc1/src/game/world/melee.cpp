#include "lc1/game/world/melee.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/horse.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace lc1 {
bool resolve_melee(Character &attacker, std::span<Character *const> targets,
                   Continent const &continent, std::span<Tree> trees, std::span<OreNode> ore_nodes,
                   Terrain const *terrain, std::function<void(Character &, float)> const &on_hit,
                   std::span<Horse *const> horses,
                   std::function<void(Horse &, float)> const &on_mount, std::span<BuildSite> sites,
                   std::function<void(glm::vec3)> const &drop_stone,
                   std::function<void(BuildSite &)> const &strike)
{
    bool breached = false;
    auto const &attack = attacker.melee();
    auto const *weapon = attack.unarmed() ? nullptr : attacker.loadout().main_hand();
    auto const pending = attacker.take_melee_sweep();
    if (weapon && weapon->definition().action() == WeaponAction::DigTerrain)
        return false;
    if (!pending || attacker.dead())
        return false;
    auto &contacts = *pending->contacts;
    // A swing has at most one damage event per victim. Once the last
    // eligible body leaves or is hit, skip the remaining samples. Recheck
    // each tick so a new arrival can still enter the same swing.
    if (horses.empty() && (!weapon || weapon->definition().action() == WeaponAction::MeleeAttack) &&
        std::ranges::none_of(targets, [&](auto const *target) {
            return target != &attacker && !target->dead() &&
                   !std::ranges::contains(contacts.characters, target->id());
        }))
        return false;
    auto const &sweep = *pending;
    float const windup = attack.windup();
    float const active_end = attack.active_end();
    float const start = std::max(sweep.begin, windup);
    float const finish = std::min(sweep.end, active_end);
    float const first = (start - sweep.begin) / (sweep.end - sweep.begin);
    float const last = (finish - sweep.begin) / (sweep.end - sweep.begin);
    float const yaw_delta = std::remainder(sweep.to_yaw - sweep.from_yaw, 360.0F);
    // Subdivide the complete active interval, including ticks spanning the whole attack.
    // Expand by the maximum half-step travel so a fast blade cannot pass between samples.
    float const angle =
        (finish - start) * ((attack.direction() == AttackDirection::Overhead ? 205.0F : 150.0F) /
                            (active_end - windup)) +
        std::abs(yaw_delta) * (last - first);
    bool const ground_chop = weapon && weapon->definition().action() == WeaponAction::ChopTree &&
                             attack.direction() == AttackDirection::Overhead;
    float const travel =
        glm::length(sweep.to - sweep.from) * (last - first) +
        (ground_chop
             ? combat::axe_lowering(attacker.height(), (finish - start) / (active_end - windup))
             : 0);
    auto const steps = static_cast<std::size_t>(
        std::max(1.0F, std::ceil(std::max(angle / MeleeAttack::sample_degrees,
                                          travel / MeleeAttack::sample_metres))));
    float const radius =
        MeleeAttack::blade_radius + (travel + attack.property().range * glm::radians(angle)) /
                                        (2.0F * static_cast<float>(steps));
    WorldCollision const collision{continent, trees, ore_nodes, terrain};
    // A stationary thrust extends monotonically from a fixed grip. Its
    // terminal segment contains every earlier sample of this tick.
    for (std::size_t step = sweep.fixed_thrust ? steps : 0; step <= steps; ++step) {
        float const progress = static_cast<float>(step) / static_cast<float>(steps);
        float const time = glm::mix(start, finish, progress);
        float const alpha = glm::mix(first, last, progress);
        auto const origin =
            glm::mix(sweep.from, sweep.to, alpha) +
            glm::vec3{0,
                      attacker.height() * combat::grip_height_scale -
                          (ground_chop
                               ? combat::axe_lowering(attacker.height(),
                                                      (time - windup) / (active_end - windup))
                               : 0),
                      0};
        auto const yaw = glm::radians(sweep.from_yaw + yaw_delta * alpha);
        auto const heading = glm::vec3{-std::sin(yaw), 0, -std::cos(yaw)};
        auto const blade =
            combat::blade_endpoint(attack.direction(), (time - windup) / (active_end - windup));
        auto const right = glm::cross(heading, glm::vec3{0, 1, 0});
        auto const tip =
            origin + attack.property().range *
                         (right * blade.x + glm::vec3{0, blade.y, 0} - heading * blade.z);
        if (weapon && !contacts.struck_wall &&
            (weapon->definition().action() == WeaponAction::MineOre ||
             weapon->definition().action() == WeaponAction::ChopTree)) {
            bool const mining = weapon->definition().action() == WeaponAction::MineOre;
            for (auto &site : sites) {
                if (!site.complete() || !site.wall() || site.stone() != mining)
                    continue;
                auto const hit = site.intersect(origin, tip, radius);
                // Stop just before contact so the struck wall does not occlude itself.
                if (!hit ||
                    collision.segment_blocked(origin, glm::mix(origin, tip, *hit * .999F), radius))
                    continue;
                site.damage(attack.property().attack);
                if (strike)
                    strike(site);
                contacts.struck_wall = true;
                breached = !site.complete();
                break;
            }
        }
        if (weapon && weapon->definition().action() == WeaponAction::ChopTree) {
            for (auto &tree : trees) {
                if (std::ranges::contains(contacts.trees, tree.keyid))
                    continue;
                bool const standing = tree.instance.cuts < tree.definition.cuts_required;
                bool const horizontal = attack.direction() == AttackDirection::Left ||
                                        attack.direction() == AttackDirection::Right;
                if (standing && horizontal) {
                    auto const extent =
                        glm::vec3{tree.definition.trunk_radius, 0, tree.definition.trunk_radius};
                    auto const hit = segment_box_fraction(
                        origin, tip, tree.position() - extent - glm::vec3{radius},
                        tree.position() + extent + glm::vec3{0, 2, 0} + glm::vec3{radius});
                    if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit),
                                                          radius, tree.keyid))
                        continue;
                    contacts.trees.push_back(tree.keyid);
                    ++tree.instance.cuts;
                }
                else if (tree.fallen() && tree.instance.pruned.value() && !tree.segmented() &&
                         attack.direction() == AttackDirection::Overhead) {
                    std::optional<float> nearest;
                    unsigned section = 0;
                    for (unsigned i = 0; i < 3; ++i) {
                        if (tree.section_detached(i))
                            continue;
                        auto const box = tree.section_bounds(i);
                        auto const hit = segment_box_fraction(
                            origin, tip, box.min - glm::vec3{radius}, box.max + glm::vec3{radius});
                        if (hit && (!nearest || *hit < *nearest)) {
                            nearest = hit;
                            section = i;
                        }
                    }
                    if (!nearest ||
                        collision.segment_blocked(origin, glm::mix(origin, tip, *nearest), radius,
                                                  tree.keyid))
                        continue;
                    tree.instance.detached.value()[section] = true;
                    contacts.trees.push_back(tree.keyid);
                }
            }
        }
        if (weapon && weapon->definition().action() == WeaponAction::MineOre) {
            for (auto &node : ore_nodes) {
                if (!node.instance.remaining || std::ranges::contains(contacts.ores, node.keyid))
                    continue;
                auto const extent = glm::vec3{node.definition.radius, 0, node.definition.radius};
                auto const hit = segment_box_fraction(
                    origin, tip, node.position() - extent - glm::vec3{radius},
                    node.position() + extent + glm::vec3{0, node.definition.height, 0} +
                        glm::vec3{radius});
                if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit), radius,
                                                      0, node.keyid))
                    continue;
                contacts.ores.push_back(node.keyid);
                auto point = glm::mix(origin, tip, *hit);
                point.y = collision.ground_height({point.x, point.z}).value_or(node.position().y);
                auto const index = node.instance.produced++;
                node.instance.drop_positions.value()[index] = std::array{point.x, point.y, point.z};
                node.instance.drops[index] = true;
                --node.instance.remaining;
                if (drop_stone) {
                    auto stone = point + right * .5F;
                    stone.y = collision.ground_height({stone.x, stone.z}).value_or(point.y);
                    drop_stone(stone);
                }
            }
        }
        for (auto *mount : horses) {
            auto &horse = *mount;
            if (std::ranges::contains(contacts.mounts, horse.keyid))
                continue;
            if (horse.rider && std::ranges::contains(contacts.characters, CharacterId{horse.rider}))
                continue;
            auto hit = horse.intersect(origin, tip, radius);
            if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit), radius))
                continue;
            contacts.mounts.push_back(horse.keyid);
            // One swing can strike the mount or its rider, even if the rider falls.
            if (horse.rider)
                contacts.characters.push_back({horse.rider});
            on_mount(horse, attack.property().attack);
        }
        for (auto *target : targets) {
            // A commanded spear thrust passes between allied shields.
            if (weapon && weapon->definition().keyid() == game::spear.keyid &&
                attack.direction() == AttackDirection::Thrust && attacker.party() &&
                target->party() == attacker.party() && attacker.engaged())
                continue;
            if (target == &attacker || target->dead() ||
                std::ranges::contains(contacts.characters, target->id()))
                continue;
            auto const hit = target->hitbox().intersect(origin, tip, radius);
            if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit), radius))
                continue;
            contacts.characters.push_back(target->id());
            if (target->blocks_melee(attacker.position(), attack.direction()))
                continue;
            if (on_hit)
                on_hit(*target, attack.property().attack);
            else
                target->take_damage(attack.property().attack);
        }
    }
    return breached;
}

void GameWorld::resolve_attacks(std::span<Character *const> by_x)
{
    float max_half_width = 0;
    for (auto const *character : by_x)
        max_half_width = std::max(max_half_width, character->half_width());
    std::vector<Character *> attack_candidates;
    std::vector<Horse *> nearby_horses;
    for (auto *character : active_)
        if (auto const bounds = character->melee().bounds()) {
            if (auto fill = character->take_shovel_stroke()) {
                auto const reach = character->point_direction() *
                                   character->loadout().main_hand()->definition().property().range;
                WorldCollision const collision{continent_, trees_, ore_nodes_, &terrain_};
                if (auto brush = collision.shovel_stroke(character->eye_position(), reach, *fill)) {
                    auto &bag = character->bag();
                    auto const &soil = game::soil;
                    bool const available =
                        *fill ? bag.quantity_of(soil.keyid) > 0
                              : bag.max_weight() - bag.total_weight() >= soil.weight;
                    if (available && !edit_terrain(*brush).empty()) {
                        if (*fill)
                            bag.remove(soil, 1);
                        else {
                            bag.add(soil, 1);
                            for (auto const &site : construction_.sites) {
                                if (!site.wall() || (!site.complete() && site.durability.value()))
                                    continue;
                                auto box = site.bounds();
                                if (segment_box_fraction(brush->from, brush->to,
                                                         box.min - brush->radius,
                                                         box.max + brush->radius)) {
                                    alert_defense(site, *character);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            auto const candidates =
                nearby_x(by_x, bounds->min.x - max_half_width, bounds->max.x + max_half_width);
            attack_candidates.assign(candidates.begin(), candidates.end());
            std::ranges::sort(attack_candidates, {}, &Character::id);
            // Let the normal blade sweep decide which nearby trunks were actually hit.
            // Only those newly cut enter the persistent roster.
            auto const existing = trees_.size();
            auto const *held = character->loadout().main_hand();
            if (held && held->definition().action() == WeaponAction::ChopTree &&
                (character->melee().direction() == AttackDirection::Left ||
                 character->melee().direction() == AttackDirection::Right)) {
                std::uint32_t next = trees_.empty() ? 1 : trees_.back().keyid + 1;
                auto candidate = [&](glm::vec3 root, float yaw, float scale, float radius,
                                     TreeSpecies species) {
                    if (terrain_.managed_tree(root))
                        return;
                    while (!next || std::ranges::find(trees_, next, &Tree::keyid) != trees_.end())
                        ++next;
                    trees_.push_back({.keyid = next++,
                                      .definition = {.trunk_radius = radius,
                                                     .scale = scale,
                                                     .yaw = yaw,
                                                     .landscape = true,
                                                     .species = species},
                                      .instance = {.position = {root.x, root.y, root.z}}});
                };
                visit_forest(continent_, *bounds, [&](LandscapeSite const &site) {
                    candidate(site.root(), site.a * 2.F * std::numbers::pi_v<float>, site.scale,
                              site.radius(), site.species);
                    return false;
                });
                for (auto index : continent_.collision_candidates(
                         (bounds->min + bounds->max) * .5F,
                         .5F * std::max(bounds->max.x - bounds->min.x,
                                        bounds->max.y - bounds->min.y))) {
                    auto const &block = continent_.blocks()[index];
                    if (block.shape != BlockShape::TreeTrunk || block.max.x < bounds->min.x ||
                        block.min.x > bounds->max.x || block.max.z < bounds->min.y ||
                        block.min.z > bounds->max.y)
                        continue;
                    auto root = trunk_position(block);
                    candidate(root, trunk_yaw(root), 1.F, (block.max.x - block.min.x) * .5F,
                              TreeSpecies::Oak);
                }
            }
            nearby_horses.clear();
            if (campaign_)
                for (auto &horse : campaign_->horses) {
                    auto center = glm::vec2{horse.x, horse.z};
                    if (!horse.dead() && horse.rider != character->id().value &&
                        glm::all(glm::greaterThanEqual(center, bounds->min - 1.6F)) &&
                        glm::all(glm::lessThanEqual(center, bounds->max + 1.6F)))
                        nearby_horses.push_back(&horse);
                }
            if (resolve_melee(
                    *character, attack_candidates, continent_, trees_, ore_nodes_, &terrain_,
                    [&](Character &victim, float damage) {
                        resolve_hit(*character, victim, damage);
                    },
                    nearby_horses,
                    [&](Horse &horse, float damage) { hit_horse(*character, horse, damage); },
                    construction_.sites,
                    [&](glm::vec3 p) {
                        dropped_items_.push_back({game::stone.keyid, {p.x, p.y, p.z}});
                    },
                    [&](BuildSite &site) {
                        alert_defense(site, *character);
                        if (!site.complete())
                            drop_contents(site);
                    }))
                sync_structures();
            auto const pending = std::span{trees_}.subspan(existing);
            if (pending.empty())
                continue;
            auto const missed = std::ranges::remove_if(
                pending, [](Tree const &tree) { return !tree.instance.cuts; });
            trees_.resize(trees_.size() - missed.size());
            if (trees_.size() == existing)
                continue;
            for (auto &tree : std::span{trees_}.subspan(existing)) {
                auto &offsets = tree.instance.ground_offsets.value();
                for (unsigned section = 0; section < offsets.size(); ++section) {
                    auto const p = tree.section_position(section);
                    if (auto ground = continent_.exterior({p.x, p.z}))
                        offsets[section] = ground->height - tree.position().y;
                }
            }
            terrain_.sync_tree_roots(trees_);
        }
}

} // namespace lc1
