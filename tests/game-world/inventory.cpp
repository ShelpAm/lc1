#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/resources/crafting.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include "support/dialog-choice.hpp"
#include <cmath>
#include <utility>

namespace tests {
void discard_and_pick_up()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player_id{1};
    auto &player = world.player(player_id);
    auto &bag = player.bag();
    check(bag.add(wood, 3), "prepare a stack of wood");
    world.update(0, {}, {}, {{player_id, {player.id(), {wood.keyid, 4}}}});
    check(world.dropped_items().empty() && bag.quantity_of(wood.keyid) == 3,
          "discard rejects an unavailable quantity without changing the bag");
    world.update(0, {}, {}, {{player_id, {CharacterId{100024}, {wood.keyid, 1}}}});
    check(world.dropped_items().empty() && bag.quantity_of(wood.keyid) == 3,
          "switching the specified character cannot discard from the current player's bag");
    world.update(0, {}, {}, {{player_id, {player.id(), {wood.keyid, 2}}}});
    auto const feet = player.position();
    auto const dropped = capture_world(world).dropped_items;
    check(dropped.size() == 2 && bag.quantity_of(wood.keyid) == 1 &&
              std::ranges::all_of(dropped,
                                  [&](auto const &item) {
                                      return item.resource == wood.keyid && item.point() == feet;
                                  }),
          "a batch produces one collectible per item at the grounded player's feet");
    check(capture_world(world).players.at(player_id).pickup_resource == wood.keyid,
          "the pickup prompt is available immediately at the player's feet");

    bag = Bag{wood.weight};
    check(bag.add(wood, 1), "fill the bag");
    update_world(world, 0, {.interact = true, .player_input_enabled = true});
    check(world.dropped_items().size() == 2 && bag.quantity_of(wood.keyid) == 1,
          "a full bag leaves ground items untouched");
    check(bag.remove(wood, 1), "make room for one pickup");
    update_world(world, 0, {.interact = true, .player_input_enabled = true});
    check(world.dropped_items().size() == 1 && bag.quantity_of(wood.keyid) == 1,
          "one press of F picks up one item");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    check(world.dropped_items().size() == 1 && world.dropped_items().front().point() == feet &&
              world.player(player_id).bag().quantity_of(wood.keyid) == 1,
          "loading preserves only the uncollected item and the picked-up inventory");

    auto &wearer = world.player(player_id);
    auto proportions = wearer.proportions();
    proportions.scale = 1.6F;
    check(wearer.set_proportions(world.continent(), proportions), "enlarge the helmet wearer");
    auto const fitted_half_width = wearer.half_width();
    wearer.bag() = Bag{iron_helmet.weight};
    check(wearer.bag().add(iron_helmet, 1), "prepare a helmet fitted to a larger character");
    world.update(0, {}, {}, {{player_id, {wearer.id(), {iron_helmet.keyid, 1}}}});
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const fitted =
        std::ranges::find(world.dropped_items(), iron_helmet.keyid, &DroppedItem::resource);
    check(fitted != world.dropped_items().end() && fitted->fit_half_width.value() &&
              std::abs(*fitted->fit_half_width.value() - fitted_half_width) < 0.001F,
          "a dropped helmet retains its wearer's fit across save and load");
}

void mounted_helmet_fit()
{
    using namespace lc1;
    TestSaveSlot slot;
    auto data = Save{slot.directory()}.data();
    auto &rider = *std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid);
    rider.body.value().half_width = .25F;
    rider.proportions.value().scale = 1.25F;
    rider.bag = {{game::iron_helmet.keyid, 1}};
    data.session.campaign.emplace().horses = {{1, 1, 1, 0, 0, 64, 0}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    constexpr PlayerId player{1};
    constexpr auto fit = .25F * 1.25F;
    auto const frame = capture_world(world);
    auto const &view = frame.player(player);
    check(view.pose.body.half_width > fit && view.base_body == rider.body.value() &&
              view.proportions == rider.proportions.value(),
          "a wider mounted collision body leaves the rider's model dimensions intact");
    world.update(0, {}, {}, {{player, {world.player(player).id(), {game::iron_helmet.keyid, 1}}}});
    Save::write(slot.directory(), world.snapshot());
    auto const restored = Save{slot.directory()};
    check(restored.dropped_items().size() == 1 &&
              restored.dropped_items().front().fit_half_width.value() == fit,
          "a helmet dropped while riding retains the scaled rider's width after reload");
}

void iron_helmet_salvage()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot slot;
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &player = world.player(PlayerId{1});
    world.spawn_npc(player.party()->keyid(), {.keyid = 9004, .name = "Blacksmith"},
                    {.position = player.position() + glm::vec3{0, 0, -1}});
    auto &bag = player.bag();
    check(bag.add(iron_helmet, 1), "prepare a wearable helmet");
    world.update(0, {}, {{PlayerId{1}, {player.id(), iron_helmet.keyid, true}}});

    auto const line_seconds = world.dialogs().catalog().settings().line_seconds;
    auto const respond = [&](int index) {
        update_world(world, 0, {.player_input_enabled = true, .response_index = index});
    };
    auto const advance = [&] { update_world(world, line_seconds, {.player_input_enabled = true}); };
    auto const dialog = [&]() -> Dialog const & {
        auto const *active = world.dialogs().find(player);
        check(active != nullptr, "blacksmith conversation is active");
        return *active;
    };

    update_world(world, 0, {.interact = true, .player_input_enabled = true});
    respond(response_index(dialog(), "salvage"));
    advance();
    auto const quote = [&] {
        return std::get<DialogSalvage>(dialog().line("blacksmith").details.at(0));
    };
    auto const review = response_index(dialog(), "review");
    check(!dialog().response_available(review) &&
              player.loadout().slots().contains(EquipmentType::Head) && quote().held == 0,
          "an equipped helmet cannot be selected");
    world.update(0, {}, {{PlayerId{1}, {player.id(), iron_helmet.keyid, false}}});
    check(bag.add(iron_helmet, 3) && bag.add(moneta, 1),
          "prepare a batch including the unequipped helmet");
    respond(review);
    check(dialog().response_available(response_index(dialog(), "review")),
          "refresh exposes the helmets now in the bag");
    respond(response_index(dialog(), "more"));
    respond(response_index(dialog(), "review"));
    advance();
    check(quote().reward == 4, "confirmation shows the actual reward for two helmets");
    respond(response_index(dialog(), "cancel"));
    advance();
    check(quote().reward == 4 && bag.quantity_of(iron_helmet.keyid) == 4 &&
              bag.quantity_of(moneta.keyid) == 1,
          "cancelling keeps the selected quantity without exchanging any items");
    respond(response_index(dialog(), "review"));
    advance();
    auto const stale = response_index(dialog(), "confirm");
    check(bag.remove(iron_helmet, 1), "change the held quantity after the confirmation is shown");
    respond(stale);
    check(!dialog().displaying_response() && quote().quantity_changed &&
              bag.quantity_of(iron_helmet.keyid) == 3 && bag.quantity_of(moneta.keyid) == 1,
          "even a still-affordable stale confirmation requires review before settlement");
    bag = Bag{3 * iron_helmet.weight + moneta.weight};
    check(bag.add(iron_helmet, 3) && bag.add(moneta, 1) && bag.total_weight() == bag.max_weight(),
          "fill the bag before retrying the reviewed confirmation");
    auto const confirm = response_index(dialog(), "confirm");
    respond(confirm);
    respond(confirm);
    check(bag.quantity_of(iron_helmet.keyid) == 1 && bag.quantity_of(moneta.keyid) == 5,
          "one confirmation consumes the selected batch and pays once even in a full bag");
    advance();
    check(dialog().line("blacksmith").salvage_reward == 4, "receipt shows the actual payment");
    respond(response_index(dialog(), "again"));
    advance();
    respond(response_index(dialog(), "review"));
    advance();
    auto const closed = response_index(dialog(), "confirm");
    update_world(world, 0, {.interact = true, .player_input_enabled = true});
    respond(closed);
    check(!world.dialogs().find(player) && bag.quantity_of(iron_helmet.keyid) == 1 &&
              bag.quantity_of(moneta.keyid) == 5,
          "ending a conversation invalidates the open confirmation");
    Save::write(slot.directory(), world.snapshot());
    world.load(Save{slot.directory()});
    auto const &restored_bag = world.player(PlayerId{1}).bag();
    check(restored_bag.quantity_of(iron_helmet.keyid) == 1 &&
              restored_bag.quantity_of(moneta.keyid) == 5,
          "save/load preserves the remaining equipment and paid Moneta");
}

void inventory_equipment_and_flashlight()
{
    using namespace lc1;
    using namespace lc1::game;
    TestSaveSlot save;
    GameWorld world{Save{save.directory()}, dialog_catalog, fixtures};
    auto &player = world.player(PlayerId{1});
    auto &bag = player.bag();
    check(dynamic_cast<MeleeWeapon const *>(world.weapons().at(sword.keyid).get()) &&
              dynamic_cast<RangedWeapon const *>(world.weapons().at(bow.keyid).get()) &&
              dynamic_cast<Flashlight const *>(world.weapons().at(flashlight.keyid).get()),
          "save discriminators create their concrete weapon definitions");
    auto request = [&](std::uint32_t id, bool equip, CharacterId target) {
        world.update(0, {}, {{PlayerId{1}, {target, id, equip}}});
    };
    for (auto const &input : iron_helmet_recipe().inputs)
        check(bag.add(*input.resource, input.quantity), "prepare crafting materials");
    check(craft(bag, iron_helmet_recipe()), "forge a wearable helmet");
    request(iron_helmet.keyid, true, player.id());
    check(player.loadout().slots().at(EquipmentType::Head)->keyid() == iron_helmet.keyid &&
              bag.quantity_of(iron_helmet.keyid) == 0,
          "crafted resource moves into the head slot");
    world.update(0, {},
                 {{PlayerId{1}, {player.id(), iron_helmet.keyid, false}},
                  {PlayerId{1}, {player.id(), iron_helmet.keyid, true}}});
    check(player.loadout().slots().contains(EquipmentType::Head) &&
              bag.quantity_of(iron_helmet.keyid) == 0,
          "unequip followed by equip in the same tick leaves the helmet worn");
    check(player.unequip(EquipmentType::Head), "return the helmet to the bag");
    world.update(0, {});
    check(!player.loadout().slots().contains(EquipmentType::Head) &&
              bag.quantity_of(iron_helmet.keyid) == 1,
          "a later tick without commands cannot replay the equip request");
    request(iron_helmet.keyid, true, player.id());
    Save::write(save.directory(), world.snapshot());
    GameWorld restored{Save{save.directory()}, dialog_catalog, fixtures};
    check(restored.player(PlayerId{1}).loadout().slots().at(EquipmentType::Head)->keyid() ==
              iron_helmet.keyid,
          "equipped crafted helmet survives save assembly");
    check(bag.add(wood, 20), "fill backpack while helmet is equipped");
    request(iron_helmet.keyid, false, player.id());
    check(player.loadout().slots().contains(EquipmentType::Head) &&
              bag.quantity_of(iron_helmet.keyid) == 0,
          "failed unequip preserves worn item and inventory");
    check(bag.remove(wood, 20), "make room for unequipping");
    request(iron_helmet.keyid, false, player.id());
    request(iron_helmet.keyid, false, player.id());
    check(!player.loadout().slots().contains(EquipmentType::Head) &&
              bag.quantity_of(iron_helmet.keyid) == 1,
          "unequipping returns exactly one item");
    request(iron_helmet.keyid, true, CharacterId{100024});
    check(bag.quantity_of(iron_helmet.keyid) == 1,
          "cannot equip an unrelated character from this backpack");
    request(moneta.keyid, true, player.id());
    request(999999, true, player.id());
    check(!player.loadout().slots().contains(EquipmentType::Head),
          "ordinary and unknown resources cannot be equipped");
    check(bag.remove(iron_helmet, 1) && bag.add(sword, 1) && bag.add(flashlight, 1),
          "prepare hand items");
    request(sword.keyid, true, player.id());
    check(bag.add(wood, 19), "fill pack before replacing heavy weapon with lighter tool");
    request(flashlight.keyid, true, player.id());
    check(player.loadout().main_hand()->definition().keyid() == sword.keyid &&
              bag.quantity_of(flashlight.keyid) == 1 && bag.quantity_of(sword.keyid) == 0,
          "failed swap cannot lose or duplicate either hand item");
    check(bag.remove(wood, 19), "make room for old weapon");
    request(flashlight.keyid, true, player.id());
    check(player.loadout().main_hand()->definition().kind() == WeaponKind::Tool &&
              bag.quantity_of(sword.keyid) == 1 && bag.quantity_of(flashlight.keyid) == 0 &&
              !player.flashlight_on(),
          "flashlight occupies the one main-hand slot, initially off");
    auto const attacks = player.melee().sequence();
    world.update(0, {{PlayerId{1}, {.swing_weapon = true}}});
    check(player.flashlight_on() && player.melee().sequence() == attacks,
          "left click toggles tool without a melee attack");
    world.update(0, {});
    check(player.flashlight_on(), "held tick does not repeatedly toggle the light");
    Save::write(save.directory(), world.snapshot());
    GameWorld lit{Save{save.directory()}, dialog_catalog, fixtures};
    check(lit.player(PlayerId{1}).flashlight_on() &&
              capture_world(lit).player(PlayerId{1}).flashlight_on,
          "save restores equipped flashlight and its switch");
    world.update(0, {{PlayerId{1}, {.swing_weapon = true}}});
    check(!player.flashlight_on(), "second left click turns the flashlight off");
    world.update(0, {{PlayerId{1}, {.swing_weapon = true}}});
    request(flashlight.keyid, false, player.id());
    check(!player.loadout().main_hand() && !player.flashlight_on() &&
              bag.quantity_of(flashlight.keyid) == 1,
          "unequipping the flashlight returns it and removes its light");
    check(bag.add(torch, 1), "prepare torch");
    request(torch.keyid, true, player.id());
    check(player.loadout().main_hand() &&
              player.loadout().main_hand()->definition().action() == WeaponAction::Torch &&
              player.loadout().main_hand()->definition().kind() == WeaponKind::Tool &&
              !player.flashlight_on(),
          "torch equips as a tool without using the flashlight switch");
    auto const torch_attacks = player.melee().sequence();
    world.update(0, {{PlayerId{1}, {.swing_weapon = true}}});
    check(player.melee().sequence() == torch_attacks, "using a torch never starts melee combat");
    Save::write(save.directory(), world.snapshot());
    GameWorld restored_torch{Save{save.directory()}, dialog_catalog, fixtures};
    check(restored_torch.player(PlayerId{1}).loadout().main_hand()->definition().action() ==
              WeaponAction::Torch,
          "equipped torch survives save loading");
    request(torch.keyid, false, player.id());
    check(!player.loadout().main_hand() && bag.quantity_of(torch.keyid) == 1,
          "torch returns to backpack on unequip");
}

void scenario_inventory()
{
    lc1::Save const seed{fixtures / "saves/01"};
    lc1::GameWorld world{seed, dialog_catalog, fixtures};
    auto &bag = world.player(lc1::PlayerId{1}).bag();
    auto const initial_weight = bag.total_weight();
    check(!bag.quantities().empty(), "scenario provides supplies for the checkpoint test");
    auto const [supply_id, initial_quantity] = *bag.quantities().begin();
    auto const *supply = lc1::game::find_resource(supply_id);
    update_world(world, 0, {});
    update_world(world, 1.0F, {});
    check(bag.total_weight() == initial_weight,
          "simulation does not refill demonstration supplies");
    check(bag.remove(*supply, 1), "consume initial supplies");
    TestSaveSlot checkpoint;
    lc1::Save::write(checkpoint.directory(), world.snapshot());
    lc1::Save const saved{checkpoint.directory()};
    lc1::GameWorld restored{saved, dialog_catalog, fixtures};
    check(restored.player(lc1::PlayerId{1}).bag().quantity_of(supply->keyid) ==
                  initial_quantity - 1 &&
              restored.player(lc1::PlayerId{1}).bag().total_weight() ==
                  initial_weight - supply->weight,
          "checkpoint restores consumed inventory without applying initial supplies again");
    world.load(saved);
    check(world.player(lc1::PlayerId{1}).bag().total_weight() == initial_weight - supply->weight,
          "in-place reload also restores inventory exactly");
}
} // namespace tests
