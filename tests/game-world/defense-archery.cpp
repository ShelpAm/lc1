#include "game-world/fixture.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace tests {
namespace {
using namespace lc1;
constexpr CharacterId archer{100024};

SerializedWorld tower_scene(TestSaveSlot const &slot)
{
    auto data = Save{slot.directory()}.data();
    data.session.example = 0;
    std::erase_if(data.characters,
                  [](auto const &c) { return c.keyid != 1 && c.keyid != archer.value; });
    for (auto &party : data.parties)
        party.members.clear();
    auto &guard = *std::ranges::find(data.characters, archer.value, &SerializedCharacter::keyid);
    guard.companion_order = CompanionOrder::None;
    guard.combat_behavior = CombatBehavior::Defensive;
    guard.equipment.clear();
    guard.main_hand = game::bow.keyid;
    guard.archery = 100;
    guard.x = 0;
    guard.y = 8;
    guard.z = 59.5F;
    std::ranges::find(data.characters, 1U, &SerializedCharacter::keyid)->z = 49.5F;

    BuildSite tower{1, guard.party, BuildKind::ArrowTower, 0, 0, 64, 0, {0, 1, 1}, 1, 1};
    tower.guards.value().push_back(archer.value);
    data.session.construction = Construction{2, {tower}, true, true};
    return data;
}
} // namespace

void defense_tower_archery()
{
    TestSaveSlot slot;
    auto data = tower_scene(slot);
    data.session.relations.value().diplomacy = {{1, 2, 0, DiplomaticStatus::War}};
    std::ranges::find(data.parties, 3U, &SerializedParty::keyid)->faction = 2;
    std::ranges::find(data.characters, archer.value, &SerializedCharacter::keyid)->bag = {
        {game::arrow.keyid, 1}};
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto const &guard = world.character(archer);
    auto const &target = world.player(PlayerId{1});
    auto const health = target.health().current();
    for (int i = 0; i < 80 && world.arrows().empty(); ++i)
        world.update(.05F, {});
    auto const alarm = capture_world(world);
    check(std::ranges::any_of(alarm.defenses,
                              [&](auto const &state) {
                                  return state.phase == DefensePhase::Alarm &&
                                         state.suspect == target.id().value;
                              }),
          "a posted tower guard identifies the hostile player and raises the alarm");
    check(world.arrows().size() == 1 && !guard.ammunition(),
          "the guard spends the only arrow in their bag");
    auto const &shot = world.arrows().front();
    check(shot.shooter == archer && shot.ammo == game::arrow.keyid && shot.position.y > 8 &&
              shot.velocity.y < 0 && shot.velocity.z < 0,
          "the guard shoots down from the tower toward the enemy");
    for (int i = 0; i < 40 && !world.arrows().empty(); ++i)
        world.update(.05F, {});
    check(target.health().current() < health && guard.position().y >= 7.99F,
          "the arrow hits the enemy while the guard stays on the firing platform");
}

void defense_guard_resupply()
{
    TestSaveSlot slot;
    auto data = tower_scene(slot);
    auto &build = data.session.construction.value();
    BuildSite other{build.next_id++, 1, BuildKind::Armory, -12, 0, 64, 0, {0, 1, 1}, 1, 1};
    BuildSite own{build.next_id++, 3, BuildKind::Armory, 12, 0, 64, 0, {0, 1, 1}, 1, 1};
    other.contents = {game::arrow.keyid};
    own.contents = {game::stone.keyid, game::bodkin.keyid};
    build.sites.insert(build.sites.end(), {other, own});
    Save::write(slot.directory(), data);
    GameWorld world{Save{slot.directory()}, dialog_catalog, fixtures};
    auto &guard = world.character(archer);
    check(!guard.ammunition(), "the posted archer starts with an empty quiver");
    for (int i = 0; i < 120 && !guard.ammunition(); ++i)
        world.update(.05F, {});
    auto stock_after_transfer = [&] {
        auto const snapshot = capture_world(world);
        auto const source = std::ranges::find(snapshot.sites, own.id, &BuildSite::id);
        auto const untouched = std::ranges::find(snapshot.sites, other.id, &BuildSite::id);
        return source != snapshot.sites.end() &&
               source->contents == std::vector{game::stone.keyid} &&
               untouched != snapshot.sites.end() && untouched->contents == other.contents;
    };
    check(guard.bag().quantity_of(game::bodkin.keyid) == 1 && stock_after_transfer(),
          "the guard takes one real arrow from the correct party's armory");
    check(guard.bag().remove(game::bodkin, 1), "exhaust the guard's ammunition");
    for (int i = 0; i < 240; ++i)
        world.update(.05F, {});
    check(!guard.ammunition() && stock_after_transfer(),
          "further supply cycles cannot create arrows or use another party's ammunition");
}
} // namespace tests
