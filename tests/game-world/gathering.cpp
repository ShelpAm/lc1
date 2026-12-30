#include "game-world/fixture.hpp"
#include "lc1/game/continent/landscape.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/dialog-choice.hpp"
#include <cmath>
#include <utility>

namespace tests {
void shovel_terrain()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.weapons.push_back({.keyid = game::shovel.keyid,
                            .attack = 0,
                            .range = 2.8F,
                            .model = {},
                            .action = WeaponAction::DigTerrain});
    auto &record = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &SerializedCharacter::keyid);
    record.main_hand = game::shovel.keyid;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const id = PlayerId{1};
    auto stroke = [&](bool fill, glm::vec3 direction) {
        world.update(
            0,
            {{id,
              {.swing_weapon = !fill, .secondary_pressed = fill, .point_direction = direction}}});
        for (int i = 0; i < 125; ++i)
            world.update(1.F / 60, {});
    };
    glm::vec3 const down{0, -1, -0.65F};
    stroke(true, down);
    stroke(false, {0, 1, 0});
    check(world.terrain().empty(), "empty shovel and missed swings leave terrain intact");
    stroke(false, down);
    check(!world.terrain().empty() && world.player(id).bag().quantity_of(game::soil.keyid) == 1,
          "a shovel swing collects soil once");
    auto const center = world.player(id).eye_position() + down * world.player(id).eye_position().y;
    auto const grid = glm::ivec3(glm::round(center / Terrain::spacing));
    for (int x : {-1, 0, 1})
        check(world.terrain().sample(world.continent(), grid + glm::ivec3{x, -1, 0}).density >= 0,
              "one scoop excavates a broad floor across adjacent samples");
    check(world.terrain().sample(world.continent(), grid + glm::ivec3{0, -2, 0}).density < 0,
          "the scoop has a shallow floor");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const dug = world.terrain();
    check(world.player(id).bag().quantity_of(game::soil.keyid) == 1, "soil survives reload");
    stroke(true, down);
    check(world.terrain() != dug && world.player(id).bag().quantity_of(game::soil.keyid) == 0,
          "backfill consumes collected soil");
    record.bag_capacity = 1;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    stroke(false, down);
    check(world.terrain().empty(), "insufficient capacity prevents excavation");
}

void construction_wall_combat()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.weapons.push_back({.keyid = game::pickaxe.keyid,
                            .attack = 50,
                            .range = 1.4F,
                            .model = {},
                            .action = WeaponAction::MineOre});
    data.weapons.push_back({.keyid = game::axe.keyid,
                            .attack = 50,
                            .range = 1.4F,
                            .model = {},
                            .action = WeaponAction::ChopTree});
    auto &player = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &SerializedCharacter::keyid);
    player.x = 35;
    player.z = 1;
    player.body_yaw = 0;
    player.look_yaw = 0;
    auto strike = [](GameWorld &world) {
        update_world(
            world, 0,
            {.player_intent = {.swing_weapon = true, .attack_direction = AttackDirection::Thrust}});
        for (int frame = 0; frame < 60; ++frame)
            update_world(world, .02F, {});
    };
    player.main_hand = game::axe.keyid;
    Save::write(slot.directory(), data);
    SimulationSettings settings;
    settings.character.attack_cooldown_seconds = .6F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto at_wall = [](WorldSnapshot const &state) {
        auto site = std::ranges::find_if(state.sites, [](auto const &s) {
            return s.town.value() && s.intersect({35, 1, 1}, {35, 1, -5});
        });
        check(site != state.sites.end(), "there is a town wall in reach of the tool");
        return *site;
    };
    auto const before = capture_world(world);
    auto const intact = at_wall(before);
    strike(world);
    check(at_wall(capture_world(world)).durability.value() == intact.durability.value(),
          "chopping stone with an axe does not breach it");
    player.main_hand = game::pickaxe.keyid;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    strike(world);
    auto damaged = at_wall(capture_world(world));
    check(damaged.complete() && damaged.durability.value() == intact.durability.value() - 50,
          "one pickaxe swing damages the stone wall only once across all blade samples");
    strike(world);
    check(!at_wall(capture_world(world)).complete(), "a second strike opens a breach");
    auto blocked = [&](Terrain const &terrain) {
        return WorldCollision{world.continent(), {}, {}, &terrain}.segment_blocked({35, 1, 1},
                                                                                   {35, 1, -5}, 0);
    };
    check(blocked(before.terrain) && !blocked(world.terrain()),
          "wall destruction changes collision without modifying an earlier snapshot");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(!blocked(world.terrain()) && at_wall(capture_world(world)).id == intact.id,
          "the destroyed segment remains an open, repairable site on reload");
}

void iron_production()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.trees = std::vector<Tree>{};
    data.session.ore_nodes =
        std::vector{OreNode{.keyid = 61,
                            .definition = {.respawn_seconds = 1},
                            .instance = {.position = {0, 0, 63}, .remaining = 1}}};
    if (!std::ranges::any_of(data.weapons, [](auto const &w) { return w.keyid == 1008; }))
        data.weapons.push_back({.keyid = 1008,
                                .attack = 0,
                                .range = 1.4F,
                                .model = {},
                                .action = WeaponAction::MineOre});
    auto &record = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &SerializedCharacter::keyid);
    record.main_hand = 1008;
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    WorldCollision ore_collision{world.continent(), {}, world.ore_nodes()};
    check(!ore_collision.can_stand({0, 0, 63}, 0.3F, 1.8F), "full ore blocks a character body");
    auto stopped = ore_collision.move({0, 0, 65}, {0, -5}, 0.3F, 1.8F);
    check(stopped.z >= 63.9F && stopped.z < 65, "movement sweep stops at the ore surface");
    check(ore_collision.segment_blocked({0, 1, 65}, {0, 1, 61}, 0) &&
              ore_collision.camera_fraction({0, 1, 65}, {0, 1, 61}, 0.1F) < 1,
          "ore blocks attacks and the camera");
    for (auto direction : {AttackDirection::Left, AttackDirection::Right, AttackDirection::Overhead,
                           AttackDirection::Thrust}) {
        world.load(Save{slot.directory()});
        update_world(world, 0,
                     {.player_intent = {.swing_weapon = true, .attack_direction = direction}});
        update_world(world, 0.6F, {});
        check(world.ore_nodes()[0].instance.produced == 1,
              "every pickaxe attack direction can mine");
        check(std::ranges::count(world.dropped_items(), stone.keyid, &DroppedItem::resource) == 1,
              "the same hit releases one piece of building stone");
    }
    record.z = 62;
    record.body_yaw = 180;
    record.look_yaw = 0;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    update_world(world, 0.6F, {});
    check(world.ore_nodes()[0].drop_position(0).z < 63,
          "mining from the north drops ore at the north impact face");
    record.z = 64;
    record.body_yaw = 0;
    Save::write(slot.directory(), data);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.player_intent = {.swing_weapon = true}});
    update_world(world, 0.6F, {});
    check(world.ore_nodes()[0].instance.remaining == 0 &&
              world.ore_nodes()[0].instance.produced == 1,
          "one pickaxe swing extracts one unit, including a tick spanning the whole swing");
    check(world.ore_nodes()[0].instance.drops[0], "mining creates a world drop before bag pickup");
    update_world(world, 2, {});
    check(world.ore_nodes()[0].instance.remaining == 0, "uncollected ore prevents recovery");
    WorldCollision depleted_collision{world.continent(), {}, world.ore_nodes()};
    check(depleted_collision.can_stand({0, 0.3F, 63}, 0.3F, 1.8F) &&
              !depleted_collision.can_stand({0, 0, 63}, 0.3F, 1.8F),
          "depleted ore retains only its low remnant collision");
    check(!depleted_collision.segment_blocked({0, 1, 65}, {0, 1, 61}, 0),
          "depleted remnant no longer blocks a chest-height ray");
    auto const impact_position = world.ore_nodes()[0].drop_position(0);
    check(impact_position.z > 63, "mining from the south drops ore at the south impact face");
    auto checkpoint = world.snapshot();
    Save::write(slot.directory(), checkpoint);
    world.load(Save{slot.directory()});
    check(world.ore_nodes()[0].drop_position(0) == impact_position,
          "saved drop keeps its actual impact location");
    auto &actor = world.player(PlayerId{1});
    actor.bag() = Bag{0};
    // Move close to the first drop, facing it.
    auto saved = world.snapshot();
    auto &r = *std::ranges::find(saved.characters, actor.id().value, &SerializedCharacter::keyid);
    auto const drop = world.ore_nodes()[0].drop_position(0);
    check(world.ore_nodes()[0].instance.drop_positions.value()[0].has_value(),
          "mining saves an actual impact position");
    r.x = drop.x;
    r.z = drop.z + 1;
    r.body_yaw = 0;
    r.look_yaw = 0;
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
    update_world(world, 0, {.interact = true});
    check(world.ore_nodes()[0].instance.drops[0], "full bag preserves the drop");
    world.player(PlayerId{1}).bag() = Bag{pig_iron.weight + stone.weight};
    update_world(world, 0, {.interact = true});
    check(!world.ore_nodes()[0].instance.drops[0] &&
              world.player(PlayerId{1}).bag().quantity_of(pig_iron.keyid) == 1 &&
              world.player(PlayerId{1}).bag().quantity_of(stone.keyid) == 0,
          "F collects exactly one unit of pig iron and leaves the stone");
    update_world(world, 0.5F, {});
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    update_world(world, 0.5F, {});
    check(world.ore_nodes()[0].instance.remaining >= 1 &&
              world.ore_nodes()[0].instance.remaining <= 3,
          "recovery resumes from saved elapsed game time");
    update_world(world, 0, {.interact = true});
    check(world.player(PlayerId{1}).bag().quantity_of(stone.keyid) == 1 &&
              !std::ranges::contains(world.dropped_items(), stone.keyid, &DroppedItem::resource),
          "unclaimed stone survives reload and ore recovery and can be picked up separately");
}

void processing_checkpoint()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &customer = world.player(PlayerId{1});
    Character smith{world.continent(),
                    {.position = customer.position()},
                    {.keyid = 9004, .name = "Test smith"}};
    auto const &catalog = world.dialogs().catalog();
    auto const &script = catalog.script("blacksmith");
    Dialog dialog{script};
    customer.bag() = Bag{2 * pig_iron.weight + moneta.weight};
    check(customer.bag().add(pig_iron, 2) && customer.bag().add(moneta, 1),
          "prepare dialogue inputs");
    check(dialog.start(customer, smith), "start smith dialogue");
    dialog.respond(customer, response_index(dialog, "process"));
    auto const seconds = catalog.settings().line_seconds;
    dialog.update(seconds, false, seconds);
    auto const confirm = response_index(dialog, "process_confirm");
    check(dialog.response_available(confirm), "processing confirmation is enabled with inputs");
    customer.bag().remove(moneta, 1);
    dialog.respond(customer, confirm);
    check(!dialog.displaying_response() && !dialog.response_available(confirm) &&
              customer.bag().quantity_of(pig_iron.keyid) == 2,
          "stale confirmation keeps inputs and disables processing");
    customer.bag().add(moneta, 1);
    dialog.respond(customer, confirm);
    dialog.respond(customer, confirm);
    check(customer.bag().quantity_of(iron.keyid) == 1 &&
              customer.bag().quantity_of(pig_iron.keyid) == 0,
          "one confirmation processes exactly one batch");
    dialog.clear();
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.player(PlayerId{1}).bag().quantity_of(iron.keyid) == 1,
          "processed iron survives save/load");
}

void authored_tree_placements()
{
    lc1::GameWorld world{lc1::Save{fixtures / "saves/01"}, dialog_catalog, fixtures};
    lc1::WorldCollision const collision{world.continent()};
    for (auto const &tree : world.trees()) {
        auto const p = tree.position();
        auto const ground = collision.ground_height({p.x, p.z});
        check(ground && std::abs(*ground - p.y) < 0.01F, "authored trees stand on the terrain");
        check(collision.can_stand(p, tree.definition.trunk_radius, 8),
              "authored trees stay clear of buildings and impassable terrain");
        check(world.continent().road_at({p.x, p.z}) == nullptr, "authored trees keep roads clear");
    }
}

void forest_logging()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.trees = std::vector<Tree>{};
    data.weapons.push_back({.keyid = game::axe.keyid,
                            .attack = 10,
                            .range = 1.1F,
                            .model = {},
                            .action = WeaponAction::ChopTree});
    auto &player = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &SerializedCharacter::keyid);
    player.main_hand = game::axe.keyid;
    player.model = ModelConfig{};
    SimulationSettings settings;
    settings.character.attack_cooldown_seconds = .8F;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures, {}, settings};
    auto const &land = world.continent();
    // Use a real generated tree with space for the player and the falling stem.
    // A non-default species makes lost identity visible after the first hit or reload.
    TreeSpecies species = TreeSpecies::Oak;
    glm::vec3 root{};
    WorldCollision const collision{land};
    bool const found = visit_forest(land, land.bounds(), [&](LandscapeSite const &site) {
        if (site.species == TreeSpecies::Oak ||
            std::abs(std::sin(site.a * 2.F * std::numbers::pi_v<float>)) > .1F ||
            site.normal.y < .995F)
            return false;
        auto const p = site.base;
        for (int i = -7; i <= 7; ++i) {
            auto const ground = land.ground_height({p.x + i, p.z + 1.F});
            if (!ground || std::abs(*ground - p.y) > .5F ||
                !collision.can_stand({p.x + i, *ground + .2F, p.z + 1.F}, .3F, 1.8F))
                return false;
        }
        root = site.root();
        species = site.species;
        return true;
    });
    check(found, "a non-oak tree with room for the player and falling stem is available");
    auto approach = [&](glm::vec3 point, SerializedWorld &saved) {
        auto &actor = *std::ranges::find(saved.characters, saved.session.players.front().character,
                                         &SerializedCharacter::keyid);
        actor.x = point.x;
        actor.z = point.z + 1.05F;
        actor.y = land.ground_height({actor.x, actor.z}).value() + .2F;
        actor.body_yaw = 0;
        Save::write(slot.directory(), saved);
        world.load(Save{slot.directory()});
        update_world(world, .5F, {});
    };
    auto swing = [&](AttackDirection direction) {
        update_world(world, 0,
                     {.player_intent = {.swing_weapon = true, .attack_direction = direction}});
        for (int i = 0; i < 60; ++i)
            update_world(world, 1.F / 60, {});
    };
    approach(root, data);
    swing(AttackDirection::Overhead);
    check(world.trees().empty(), "a vertical swing leaves the wild forest unmodified");
    swing(AttackDirection::Left);
    check(world.trees().size() == 1 && world.trees().front().instance.cuts == 1 &&
              world.terrain().managed_tree(root),
          "first axe hit replaces only the struck landscape tree");
    check(world.trees().front().definition.species.value() == species,
          "the first cut keeps the generated species");
    auto const id = world.trees().front().keyid;
    auto saved = world.snapshot();
    approach(root, saved);
    check(world.trees().size() == 1 && world.trees().front().definition.species.value() == species,
          "the partly cut tree keeps its species after a save and reload");
    auto const cuts = world.trees().front().definition.cuts_required;
    for (unsigned i = 1; i < cuts; ++i)
        swing(AttackDirection::Right);
    update_world(world, Tree::fall_duration, {});
    check(world.trees().size() == 1 && world.trees().front().keyid == id &&
              world.trees().front().fallen(),
          "horizontal swings after reload fell the same tree once");
    auto const high = root + glm::vec3{0, 2.5F, 0};
    check(!WorldCollision{land, world.trees(), {}, &world.terrain()}.segment_blocked(
              high - glm::vec3{0, 0, 1}, high + glm::vec3{0, 0, 1}, 0),
          "the old standing trunk no longer obstructs the air above the stump");
    for (unsigned i = 0; i < 3; ++i) {
        auto const point = world.trees().front().section_position(i);
        saved = world.snapshot();
        approach(point, saved);
        if (!i) {
            update_world(world, 0, {.interact = true});
            update_world(world, Tree::prune_duration, {});
            check(world.trees().front().instance.pruned.value(),
                  "a fallen wild tree can be pruned");
        }
        swing(AttackDirection::Overhead);
        check(world.trees().front().section_detached(i),
              "an overhead cut detaches the targeted section");
        update_world(world, 0, {.interact = true});
        check(world.trees().front().instance.collected.value()[i],
              "detached wild wood can be collected");
    }
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.player(PlayerId{1}).bag().quantity_of(game::wood.keyid) == 3 &&
              world.trees().front().collision_boxes().size() == 1 &&
              world.terrain().managed_tree(root),
          "a reload retains three wood, only stump collision, and no regenerated tree");
}

void prototype_logging()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.continent = {"prototype", 1};
    data.session.trees = std::vector<Tree>{};
    data.weapons.push_back({.keyid = game::axe.keyid,
                            .attack = 10,
                            .range = 1.1F,
                            .model = {},
                            .action = WeaponAction::ChopTree});
    auto const land = Continent::make_prototype();
    auto const blocks = land.blocks();
    auto const trunk = std::ranges::find_if(blocks, [&](ContinentBlock const &b) {
        return b.shape == BlockShape::TreeTrunk &&
               WorldCollision{land}.can_stand(trunk_position(b) + glm::vec3{0, 0, 1.2F}, .3F, 1.8F);
    });
    check(trunk != blocks.end(), "prototype has a tree reachable with an axe");
    auto const root = trunk_position(*trunk);
    for (auto &actor : data.characters) {
        if (actor.keyid == data.session.players.front().character) {
            actor.x = root.x;
            actor.z = root.z + 1.2F;
            actor.main_hand = game::axe.keyid;
            actor.model = ModelConfig{};
        }
        else if (actor.keyid == data.session.example) {
            actor.x = 36;
            actor.y = 7.8F;
            actor.z = 23;
            actor.patrol = true;
        }
    }
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    for (unsigned hit = 0; hit < TreeDefinition{}.cuts_required; ++hit) {
        update_world(
            world, 0,
            {.player_intent = {.swing_weapon = true, .attack_direction = AttackDirection::Left}});
        update_world(world, 2.1F, {});
    }
    update_world(world, Tree::fall_duration, {});
    check(world.trees().size() == 1 && world.trees().front().fallen(),
          "prototype trunk is cut once and falls");
    WorldCollision const collision{world.continent(), world.trees(), {}, &world.terrain()};
    check(!collision.segment_blocked(root + glm::vec3{0, 1, 0}, root + glm::vec3{0, 11, 0}, 0),
          "the old trunk and crown do not survive above the stump");
}

void tree_felling_and_processing()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    data.session.trees = std::vector{Tree{.keyid = 42,
                                          .definition = {.trunk_radius = 0.35F, .cuts_required = 2},
                                          .instance = {.position = {0, 0, 63}}}};
    if (!std::ranges::any_of(data.weapons, [](auto const &w) { return w.keyid == 1007; }))
        data.weapons.push_back({.keyid = 1007,
                                .attack = 10,
                                .range = 1.1F,
                                .model = {},
                                .action = WeaponAction::ChopTree});
    auto &record = *std::ranges::find(data.characters, data.session.players.front().character,
                                      &SerializedCharacter::keyid);
    record.main_hand = 1007;
    record.model = ModelConfig{};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    update_world(
        world, 0,
        {.player_intent = {.swing_weapon = true, .attack_direction = AttackDirection::Left}});
    update_world(world, 0.4F, {});
    check(world.trees()[0].instance.cuts == 1, "horizontal axe hit advances the tree cut stage");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.trees()[0].instance.cuts == 1, "partly cut tree survives save and load");
    update_world(
        world, 0,
        {.player_intent = {.swing_weapon = true, .attack_direction = AttackDirection::Right}});
    update_world(world, 0.4F, {});
    check(world.trees()[0].instance.cuts == 2 && !world.trees()[0].fallen(),
          "last cut starts falling");
    update_world(world, Tree::fall_duration, {});
    check(world.trees()[0].fallen(), "tree finishes falling on simulation time");
    auto snapshot = capture_world(world);
    // Approach the first section from the south side.
    auto saved = world.snapshot();
    auto &actor = *std::ranges::find(saved.characters, saved.session.players.front().character,
                                     &SerializedCharacter::keyid);
    actor.x = world.trees()[0].section_position(0).x;
    actor.y = 0;
    actor.z = 64.1F;
    actor.body_yaw = 0;
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
    update_world(world, 0, {});
    check(world.players().at(PlayerId{1}).tree_target.has_value(), "fallen trunk offers pruning");
    update_world(world, 0, {.interact = true});
    check(!world.trees()[0].instance.pruned.value(),
          "F starts pruning without removing branches immediately");
    update_world(world, .75F, {});
    update_world(world, 1.25F, {.player_intent = {.move = {1, 0}}});
    check(!world.players().at(PlayerId{1}).pruning && !world.trees()[0].instance.pruned.value(),
          "moving interrupts pruning even on its completion tick");
    world.load(Save{slot.directory()});
    update_world(world, 0, {.interact = true});
    update_world(world, .75F, {});
    update_world(world, 1.25F, {.player_intent = {.swing_weapon = true}});
    check(!world.players().at(PlayerId{1}).pruning && !world.trees()[0].instance.pruned.value(),
          "an attack interrupts pruning even if the attack ends within the tick");
    world.load(Save{slot.directory()});
    update_world(world, 0, {.interact = true});
    update_world(world, 1, {});
    check(capture_world(world).players.at(PlayerId{1}).pruning_progress == .5F,
          "snapshot exposes half progress after one second");
    update_world(world, 0, {.interact = true});
    update_world(world, .5F, {});
    check(!world.trees()[0].instance.pruned.value(),
          "interrupted work restarts from zero and repeated F does not reset it");
    update_world(world, .5F, {});
    check(world.trees()[0].instance.pruned.value() && !world.players().at(PlayerId{1}).pruning,
          "two uninterrupted seconds remove branches and dismiss progress");
    saved = world.snapshot();
    saved.session.trees.value()[0].instance.detached.value()[0] = true;
    Save::write(slot.directory(), saved);
    world.load(Save{slot.directory()});
    check(!world.trees()[0].section_detached(1) && !world.trees()[0].section_detached(2),
          "save preserves the attached remainder");
    auto &player = world.player(PlayerId{1});
    auto const original_bag = player.bag();
    player.bag() = game::Bag{0};
    update_world(world, 0, {.interact = true});
    check(!world.trees()[0].instance.collected.value()[0], "full bag leaves wood in the world");
    player.bag() = original_bag;
    auto const quantity = player.bag().quantity_of(game::wood.keyid);
    update_world(world, 0, {.interact = true});
    check(world.trees()[0].instance.collected.value()[0],
          "F collects one detached section while the rest remains uncut");
    check(player.bag().quantity_of(game::wood.keyid) == quantity + 1,
          "one segment yields one Wood");
    update_world(world, 0, {.interact = true});
    check(player.bag().quantity_of(game::wood.keyid) == quantity + 1,
          "collected section cannot be duplicated");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.trees()[0].instance.collected.value()[0],
          "processing and collection survive reload");
}
} // namespace tests
