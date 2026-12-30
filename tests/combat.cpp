#include "character-input.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/melee.hpp"
#include "support/check.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace tests {
template <typename F> void rejects(F &&action)
{
    try {
        action();
    }
    catch (lc1::Error const &) {
        return;
    }
    throw std::runtime_error("expected invalid combat input to be rejected");
}

lc1::ContinentData terrain(std::vector<lc1::ContinentBlock> blocks)
{
    return {
        .origin = {-16, -16},
        .tile_size = 16,
        .tiles = std::vector(2, std::vector<lc1::TileData>(2)),
        .spawn = {0, 0, 0},
        .patches = {},
        .blocks = std::move(blocks),
        .locations = {},
        .roads = {},
    };
}

lc1::CharacterInit config(std::uint32_t id, lc1::Weapon *weapon = nullptr)
{
    lc1::CharacterInit result{};
    result.keyid = id;
    if (weapon)
        result.main_hand = weapon;
    return result;
}

struct Arena {
    lc1::Continent world;
    lc1::MeleeWeapon weapon{1001, {.attack = 10, .range = 1.5F}};
    lc1::Character attacker;
    lc1::Character target;
    std::array<lc1::Character *, 2> characters{&attacker, &target};

    explicit Arena(std::vector<lc1::ContinentBlock> blocks = {}, glm::vec3 target_at = {0, 0, -1})
        : world{terrain(std::move(blocks))},
          attacker{world, {.position = {0, 0, 0}}, config(1, &weapon)},
          target{world, {.position = target_at}, config(2)}
    {
    }

    void swing()
    {
        lc1::CharacterIntent intent{};
        intent.swing_weapon = true;
        apply_character_intent(attacker, 0, world, intent);
        attacker.set_controller(nullptr);
    }

    void step(float delta)
    {
        for (auto *character : characters)
            character->update(delta, world);
        for (auto *character : characters)
            lc1::resolve_melee(*character, characters, world);
    }
};

void axe_tree_hits()
{
    using namespace lc1;
    for (auto const direction : {AttackDirection::Left, AttackDirection::Right,
                                 AttackDirection::Overhead, AttackDirection::Thrust}) {
        Continent world{terrain({})};
        Axe axe{1007, {.attack = 10, .range = 1.1F}};
        Character user{world, {.position = {0, 0, 0}}, config(1, &axe)};
        std::array trees{Tree{.keyid = 1,
                              .definition = {.trunk_radius = 0.35F, .cuts_required = 2},
                              .instance = {.position = {0, 0, -1}}}};
        apply_character_intent(user, 0, world,
                               {.swing_weapon = true, .attack_direction = direction});
        for (int i = 0; i < 20; ++i) {
            user.update(0.02F, world);
            lc1::resolve_melee(user, {}, world, trees);
        }
        auto const horizontal =
            direction == AttackDirection::Left || direction == AttackDirection::Right;
        check(trees[0].instance.cuts == (horizontal ? 1U : 0U),
              "only horizontal axe strikes cut a tree, at most once across active ticks");
        check(!WorldCollision{world, trees}.can_stand({0, 0, -1}, 0.2F, 1.8F),
              "standing trunks block character movement");
    }
    for (bool axe_equipped : {false, true}) {
        Continent world{terrain({})};
        Axe axe{1007, {.attack = 10, .range = 1.1F}};
        MeleeWeapon sword{1001, {.attack = 10, .range = 1.1F}};
        Character user{world,
                       {.position = {0, 0, 0}},
                       config(1, axe_equipped ? static_cast<Weapon *>(&axe) : &sword)};
        std::array trees{Tree{.keyid = 1,
                              .definition = {},
                              .instance = {.position = {0, 0, axe_equipped ? -4.0F : -1.0F}}}};
        apply_character_intent(user, 0, world,
                               {.swing_weapon = true, .attack_direction = AttackDirection::Left});
        user.update(1, world);
        lc1::resolve_melee(user, {}, world, trees);
        check(trees[0].instance.cuts == 0, "a sword or an out-of-range axe cannot cut trees");
    }
    auto wall = ContinentBlock{.min = {-2, 0, -0.6F}, .max = {2, 3, -0.5F}};
    Continent world{terrain({wall})};
    Axe axe{1007, {.attack = 10, .range = 1.1F}};
    Character user{world, {.position = {0, 0, 0}}, config(1, &axe)};
    std::array trees{Tree{.keyid = 1, .definition = {}, .instance = {.position = {0, 0, -1}}}};
    apply_character_intent(user, 0, world,
                           {.swing_weapon = true, .attack_direction = AttackDirection::Left});
    user.update(1, world);
    lc1::resolve_melee(user, {}, world, trees);
    check(trees[0].instance.cuts == 0, "walls block axe hits on trees");
}

void fallen_tree_processing()
{
    using namespace lc1;
    Continent world{terrain({})};
    Axe axe{1007, {.attack = 10, .range = 1.1F}};
    for (bool pruned : {false, true})
        for (auto direction : {AttackDirection::Left, AttackDirection::Right,
                               AttackDirection::Overhead, AttackDirection::Thrust}) {
            std::array trees{Tree{
                .keyid = 1,
                .definition = {},
                .instance = {.position = {0, 0, 0}, .cuts = 4, .fall_time = 4, .pruned = pruned}}};
            auto const point = trees[0].section_position(0) + glm::vec3{0, 0, 0};
            Character user{world, {.position = {point.x, 0, point.z + 1}}, config(1, &axe)};
            apply_character_intent(user, 0, world,
                                   {.swing_weapon = true, .attack_direction = direction});
            for (int tick = 0; tick < 30; ++tick) {
                user.update(.02F, world, trees);
                lc1::resolve_melee(user, {}, world, trees);
            }
            check(trees[0].section_detached(0) ==
                      (pruned && direction == AttackDirection::Overhead),
                  "only an overhead hit on a pruned trunk advances its cut, once per swing");
        }
    std::array trees{
        Tree{.keyid = 1,
             .definition = {},
             .instance = {.position = {0, 0, 0}, .cuts = 4, .fall_time = 4, .pruned = true}}};
    for (unsigned cut = 0; cut < 3; ++cut) {
        auto const point = trees[0].section_position(cut) + glm::vec3{0, 0, 0};
        Character user{world, {.position = {point.x, 0, point.z + 1}}, config(1, &axe)};
        for (unsigned hit = 0; hit < 2; ++hit) {
            apply_character_intent(
                user, 0, world,
                {.swing_weapon = true, .attack_direction = AttackDirection::Overhead});
            user.update(combat::cooldown, world, trees);
            lc1::resolve_melee(user, {}, world, trees);
            check(trees[0].section_detached(cut),
                  "the first strike detaches the section immediately");
        }
        check(trees[0].section_detached(cut), "one hit detaches the targeted section");
        for (unsigned other = cut + 1; other < 3; ++other)
            check(!trees[0].section_detached(other),
                  "repeated hits on detached wood do not cut another section");
        check(trees[0].segmented() == (cut == 2), "the remainder stays attached until struck");
    }
    WorldCollision collision{world, trees};
    auto const point = trees[0].section_position(1);
    check(!collision.can_stand(point, .2F, 1.8F), "fallen wood blocks the character body");
    check(collision.segment_blocked(point + glm::vec3{0, .3F, 2}, point + glm::vec3{0, .3F, -2}, 0),
          "wood occludes blade segments");
    check(collision.camera_fraction(point + glm::vec3{0, .3F, 2}, point + glm::vec3{0, .3F, -2},
                                    .1F) < 1,
          "wood blocks the third-person camera");
    check(collision.support_below(point + glm::vec3{0, 1, 0}, 1)->height > .6F,
          "wood supports a character above it");
    Character overlapping{world, {.position = point}, config(2)};
    overlapping.update(.02F, world, trees);
    check(
        collision.can_stand(overlapping.position(), overlapping.half_width(), overlapping.height()),
        "new fallen geometry resolves a character overlap before movement");
    trees[0].instance.collected.value()[1] = true;
    check(collision.can_stand(point, .2F, 1.8F), "collected section releases its collision volume");
    check(
        !collision.segment_blocked(point + glm::vec3{0, .3F, 2}, point + glm::vec3{0, .3F, -2}, 0),
        "collected section no longer occludes");
}

void overhead_reaches_log_underfoot()
{
    using namespace lc1;
    Continent world{terrain({})};
    Axe axe{1007, {.attack = 10, .range = 1.1F}};
    for (float height : {1.4F, 1.8F, 2.0F}) {
        std::array trees{
            Tree{.keyid = 1,
                 .definition = {},
                 .instance = {.position = {0, 0, 0}, .cuts = 4, .fall_time = 4, .pruned = true}}};
        auto point = trees[0].section_position(0);
        point.y += 2 * trees[0].definition.trunk_radius;
        Character user{world,
                       {.position = point},
                       config(1, &axe),
                       {.height = height, .eye_height = height * .9F}};
        apply_character_intent(
            user, 0, world, {.swing_weapon = true, .attack_direction = AttackDirection::Overhead});
        for (int tick = 0; tick < 20; ++tick) {
            user.update(.02F, world, trees);
            lc1::resolve_melee(user, {}, world, trees);
        }
        check(trees[0].section_detached(0),
              "overhead axe swing reaches the log supporting the character's feet");
    }
}

void directional_attacks()
{
    using lc1::AttackDirection;
    for (auto direction : {AttackDirection::Overhead, AttackDirection::Left, AttackDirection::Right,
                           AttackDirection::Thrust}) {
        Arena arena;
        auto const health = arena.target.health().current();
        lc1::CharacterIntent intent{
            .swing_weapon = true, .hold_attack = true, .attack_direction = direction};
        apply_character_intent(arena.attacker, 0.1F, arena.world, intent);
        intent.swing_weapon = false;
        intent.attack_direction =
            direction == AttackDirection::Left ? AttackDirection::Right : AttackDirection::Left;
        apply_character_intent(arena.attacker, 3, arena.world, intent);
        check(arena.attacker.melee().direction() == direction,
              "initial direction survives later preparation input");
        lc1::resolve_melee(arena.attacker, arena.characters, arena.world);
        check(arena.attacker.preparing_attack() && arena.target.health().current() == health,
              "holding an attack never deals damage, even beyond the cooldown");
        intent.hold_attack = false;
        intent.release_attack = true;
        apply_character_intent(arena.attacker, 0.2F, arena.world, intent);
        lc1::resolve_melee(arena.attacker, arena.characters, arena.world);
        check(!arena.attacker.preparing_attack() && arena.target.health().current() == health - 10,
              "releasing each direction hits a target in front exactly once");
        arena.attacker.update(0, arena.world);
        check(!arena.attacker.melee().bounds(),
              "a zero-time update does not generate an empty blade sweep");
        arena.step(1);
        check(arena.target.health().current() == health - 10,
              "recovery cannot repeat a released hit");
    }
    {
        Arena arena;
        apply_character_intent(arena.attacker, 0.01F, arena.world,
                               {.swing_weapon = true, .hold_attack = true});
        apply_character_intent(arena.attacker, 0.1F, arena.world,
                               {.hold_attack = true, .attack_direction = AttackDirection::Left});
        apply_character_intent(
            arena.attacker, 0.1F, arena.world,
            {.body_yaw = 45, .hold_attack = true, .attack_direction = AttackDirection::Thrust});
        check(arena.attacker.melee().direction() == AttackDirection::Left &&
                  arena.attacker.body_yaw() == 45,
              "first deliberate preparation direction locks while subsequent aim still turns");
        apply_character_intent(
            arena.attacker, 0.1F, arena.world,
            {.release_attack = true, .attack_direction = AttackDirection::Right});
        check(arena.attacker.melee().direction() == AttackDirection::Left,
              "release cannot replace the locked swing type");
        arena.step(3);
        apply_character_intent(arena.attacker, 0.01F, arena.world,
                               {.swing_weapon = true,
                                .hold_attack = true,
                                .attack_direction = AttackDirection::Thrust});
        check(arena.attacker.melee().direction() == AttackDirection::Thrust,
              "new attack selects its own direction");
    }
    for (auto direction : {AttackDirection::Left, AttackDirection::Right}) {
        float const side = direction == AttackDirection::Left ? -1.0F : 1.0F;
        Arena arena{{}, {side, 0, -0.4F}};
        lc1::Character opposite{arena.world, {.position = {-side, 0, -0.4F}}, config(3)};
        std::array targets{&arena.target, &opposite};
        auto const health = arena.target.health().current();
        apply_character_intent(arena.attacker, 0.16F, arena.world,
                               {.swing_weapon = true, .attack_direction = direction});
        lc1::resolve_melee(arena.attacker, targets, arena.world);
        check(arena.target.health().current() == health - 10 &&
                  opposite.health().current() == health,
              "horizontal attacks first hit the selected side, not the opposite side");
    }
    Arena thrust{{}, {1, 0, -0.4F}};
    auto const health = thrust.target.health().current();
    apply_character_intent(thrust.attacker, 0.55F, thrust.world,
                           {.swing_weapon = true, .attack_direction = AttackDirection::Thrust});
    lc1::resolve_melee(thrust.attacker, thrust.characters, thrust.world);
    check(thrust.target.health().current() == health, "a thrust does not sweep sideways");

    Arena full_window;
    auto setup = config(4, &full_window.weapon);
    setup.animation_motion =
        lc1::AnimationMotion{.attack_start = 0, .attack_end = lc1::combat::swing_duration};
    lc1::Character actor{full_window.world, {}, std::move(setup)};
    check(actor.melee().phase() == 2, "an attack with no recovery has a finite resting phase");
    apply_character_intent(actor, 0.55F, full_window.world, {.swing_weapon = true});
    check(actor.melee().phase() == 2, "an attack with no recovery finishes in the resting phase");

    Arena cancelled;
    apply_character_intent(cancelled.attacker, 0.2F, cancelled.world,
                           {.swing_weapon = true, .hold_attack = true});
    apply_character_intent(cancelled.attacker, 1, cancelled.world, {});
    lc1::resolve_melee(cancelled.attacker, cancelled.characters, cancelled.world);
    check(cancelled.attacker.melee().progress() == 1 && !cancelled.attacker.preparing_attack() &&
              cancelled.target.health().current() == cancelled.target.health().maximum(),
          "losing held input without a release cancels preparation without attacking");
    apply_character_intent(cancelled.attacker, 0.2F, cancelled.world,
                           {.swing_weapon = true, .hold_attack = true});
    cancelled.attacker.take_damage(1);
    check(!cancelled.attacker.preparing_attack(), "being hit interrupts preparation");
}

void frontal_guard()
{
    using namespace lc1;
    Continent world{terrain({})};
    MeleeWeapon sword{game::sword.keyid, {.attack = 10, .range = 1.5F}};
    for (bool armed : {false, true}) {
        for (bool facing : {false, true}) {
            Character attacker{world, {}, config(1, &sword)};
            Character defender{
                world, {.position = {0, 0, -1}}, config(2, armed ? &sword : nullptr)};
            std::array targets{&defender};
            auto strike = [&] {
                attacker.execute({.swing_weapon = true}, combat::swing_duration, world);
                resolve_melee(attacker, targets, world);
            };
            auto const health = defender.health().current();
            defender.execute({.body_yaw = facing ? 180.F : 0.F, .guard = GuardDirection::High}, 0,
                             world);
            check(!defender.blocks_arrow(attacker.position()),
                  "a guard without a shield cannot stop an arrow");
            strike();
            if (!facing) {
                check(defender.health().current() == health - 10 && !defender.guard(),
                      "a hit from behind bypasses and interrupts the guard");
                continue;
            }
            check(defender.health().current() == health && !defender.hit_sequence(),
                  "a frontal guard stops the blade without staggering");
            defender.execute({}, 0, world);
            attacker.update(combat::cooldown, world);
            strike();
            check(defender.health().current() == health - 10,
                  "lowering the guard exposes the same target to the next swing");
        }
    }
}

void directional_guard()
{
    using namespace lc1;
    Continent world{terrain({})};
    MeleeWeapon sword{game::sword.keyid, {.attack = 10, .range = 1.5F}};
    std::array const counters{std::pair{AttackDirection::Left, GuardDirection::Right},
                              std::pair{AttackDirection::Right, GuardDirection::Left},
                              std::pair{AttackDirection::Overhead, GuardDirection::High},
                              std::pair{AttackDirection::Thrust, GuardDirection::Low}};
    for (auto [attack, required] : counters) {
        for (auto [other, guard] : counters) {
            Character attacker{world, {}, config(1, &sword)};
            Character defender{
                world, {.position = {0, 0, -1}, .rotation = {0, 180, 0}}, config(2, &sword)};
            auto const hp = defender.health().current();
            defender.execute({.guard = guard}, 0, world);
            attacker.execute({.swing_weapon = true, .attack_direction = attack},
                             combat::swing_duration, world);
            std::array targets{&defender};
            resolve_melee(attacker, targets, world);
            check(defender.health().current() == (guard == required ? hp : hp - 10),
                  "only the guard facing the incoming cut or thrust blocks its damage");
        }
    }
}

void shield_guard()
{
    using namespace lc1;
    Continent world{terrain({})};
    Equipment shield{9, EquipmentType::Shield, {}};
    Character defender{world, {}, {.keyid = 1, .equipment = {{EquipmentType::Shield, &shield}}}};
    glm::vec3 const front{0, 0, -1}, flank{1, 0, -1};
    check(defender.blocks_melee(front, AttackDirection::Thrust) && defender.blocks_arrow(front) &&
              !defender.blocks_melee(flank, AttackDirection::Thrust) &&
              !defender.blocks_arrow(flank),
          "the resting shield still protects the front");
    defender.execute({.guard = GuardDirection::Low}, 0, world);
    check(defender.blocks_melee(flank, AttackDirection::Thrust) && defender.blocks_arrow(flank) &&
              !defender.blocks_melee(-front, AttackDirection::Thrust) &&
              !defender.blocks_arrow(-front),
          "raising the shield covers an oblique attack but leaves the back exposed");
    check(!defender.blocks_melee(front, AttackDirection::Overhead) && defender.blocks_arrow(front),
          "a low shield guard misses an overhead cut but still catches arrows");
}

void polymorphic_weapon_use()
{
    static_assert(std::has_virtual_destructor_v<lc1::Weapon>);
    static_assert(!std::is_base_of_v<lc1::WeaponDefinition, lc1::Weapon>);
    static_assert(std::is_same_v<decltype(std::declval<lc1::Weapon const &>().definition()),
                                 lc1::WeaponDefinition const &>);

    class CustomWeapon final : public lc1::Weapon {
      public:
        CustomWeapon()
            : Weapon(1001, {.attack = 10, .range = 1.5F}, {}, lc1::WeaponAction::MeleeAttack)
        {
        }

        void use(lc1::Character &user) const override { user.take_damage(2); }
    } weapon;

    lc1::Continent world{terrain({})};
    lc1::Character user{world, {.position = {0, 0, 0}}, config(1, &weapon)};
    auto const health = user.health().current();
    apply_character_intent(user, 0, world, {.swing_weapon = true});
    check(user.health().current() == health - 2 && user.melee().sequence() == 0,
          "main-hand use dispatches to the derived behavior rather than its saved discriminator");

    lc1::RangedWeapon ranged{1004, {.attack = 10, .range = 20}};
    lc1::Character archer{world, {.position = {2, 0, 0}}, config(2, &ranged)};
    apply_character_intent(archer, 0, world, {.swing_weapon = true});
    check(archer.melee().sequence() == 0 && !archer.flashlight_on(),
          "ranged fire without ammunition does not dispatch melee or flashlight behavior");
}

void weapon_swap_during_swing()
{
    using namespace lc1;
    Continent world{terrain({})};
    MeleeWeapon sword{game::sword.keyid, {.attack = 10, .range = 1.5F}};
    RangedWeapon bow{game::bow.keyid, {.attack = 10, .range = 20}};
    auto init = config(1, &sword);
    init.settings.attack_cooldown_seconds = 2 * combat::swing_duration;
    Character actor{world, {}, init};
    Character target{world, {.position = {0, 0, -1}}, config(2)};
    std::array targets{&target};
    check(actor.bag().add(game::arrow, 1), "carry ammunition");
    apply_character_intent(actor, combat::swing_duration, world, {.swing_weapon = true});
    check(actor.melee().bounds().has_value(), "swing awaits world resolution");
    check(!actor.equip(game::bow, bow) && actor.melee().bounds().has_value() &&
              actor.loadout().main_hand() == &sword,
          "failed swap preserves the pending strike");
    auto const recovery = actor.attack_recovery();
    check(actor.bag().add(game::bow, 1) && actor.equip(game::bow, bow), "swap to the bow");
    resolve_melee(actor, targets, world);
    check(!target.health().lost() && !actor.melee().bounds(),
          "changing weapons discards the pending strike");
    CharacterIntent draw{.swing_weapon = true, .hold_attack = true};
    apply_character_intent(actor, 0, world, draw);
    check(recovery > 0 && actor.attack_recovery() == recovery && !actor.archery().draw(),
          "changing weapons preserves shared recovery");
    apply_character_intent(actor, recovery, world, draw);
    check(actor.archery().draw().has_value(), "bow becomes available at the end of recovery");
}

void interrupted_draw()
{
    using namespace lc1;
    Continent world{terrain({})};
    RangedWeapon bow{game::bow.keyid, {.attack = 10, .range = 20}};
    Character actor{world, {}, config(1, &bow)};
    check(actor.bag().add(game::arrow, 1), "carry ammunition");
    apply_character_intent(actor, .1F, world, {.swing_weapon = true, .hold_attack = true});
    check(actor.archery().draw().value_or(0) > 0, "start drawing");
    auto const morale = actor.morale().value();
    actor.take_damage(0);
    check(actor.preparing_attack() && actor.morale().value() == morale,
          "zero damage preserves the draw");
    actor.take_damage(1, false);
    check(!actor.preparing_attack() && actor.morale().value() < morale &&
              actor.health().lost() == 1,
          "even a non-staggering hit interrupts the draw and reduces morale");
    apply_character_intent(actor, 0, world, {.release_attack = true});
    check(!actor.take_arrow() && actor.bag().quantity_of(game::arrow.keyid) == 1,
          "a cancelled draw cannot fire or consume ammunition");
}

void damage_and_reactions()
{
    Arena arena;
    auto &target = arena.target;
    target.take_damage(10);
    check(target.health().current() == target.health().maximum() - 10 && target.hit_sequence() == 1,
          "ten damage removes ten health and records one hit");
    target.take_damage(0);
    rejects([&] { target.take_damage(-1); });
    rejects([&] { target.take_damage(std::numeric_limits<float>::quiet_NaN()); });
    check(target.health().current() == target.health().maximum() - 10 && target.hit_sequence() == 1,
          "zero and invalid damage do not change health or restart recoil");
    lc1::CharacterIntent move{};
    move.move = {1, 0};
    move.jump = true;
    move.body_yaw = 90;
    auto const before = target.position();
    TestCharacterController controller{move};
    RestoreCharacterController restore{target, target.controller()};
    target.set_controller(&controller);
    target.update(0.1F, arena.world);
    check(target.position() == before && target.body_yaw() == 0,
          "hit stun prevents movement, jumping and turning");
    target.update(0.3F, arena.world);
    target.update(0.1F, arena.world);
    check(target.position().x > before.x, "movement resumes when hit stun ends");
    target.take_damage(1000);
    check(target.dead() && target.health().current() == 0, "lethal damage clamps health at zero");
    auto const death_sequence = target.hit_sequence();
    target.take_damage(1);
    check(target.hit_sequence() == death_sequence, "a corpse cannot be hit again");
    auto const death_position = target.position();
    target.update(1, arena.world);
    check(target.position().x == death_position.x,
          "death permanently prevents horizontal movement");
    check(!target.accepts_ambient_requests(), "corpses cannot accept ambient conversations");
}

void preparation_allows_movement()
{
    for (bool animated : {false, true}) {
        Arena arena;
        auto setup = config(3, &arena.weapon);
        if (animated) {
            lc1::AnimationMotion motion{};
            for (auto clip : {lc1::CharacterAnimation::Idle, lc1::CharacterAnimation::Walk,
                              lc1::CharacterAnimation::Sprint})
                motion.clips[static_cast<std::size_t>(clip)] = {
                    .duration = 1, .speed_from = 2, .speed_to = 2};
            setup.animation_motion = motion;
        }
        lc1::Character actor{arena.world, {}, setup};
        lc1::Character walking{arena.world, {}, setup};
        lc1::CharacterIntent intent{};
        intent.move = {0, -1};
        apply_character_intent(walking, 0.1F, arena.world, intent);
        intent.swing_weapon = true;
        intent.hold_attack = true;
        intent.gait = lc1::Gait::Sprint;
        intent.jump = true;
        apply_character_intent(actor, 0.1F, arena.world, intent);
        check(actor.preparing_attack() && actor.moving() && !actor.running() &&
                  actor.position().z < 0 && actor.position().z > walking.position().z &&
                  actor.position().y == 0,
              "preparation allows slow movement immediately without sprinting or jumping");
        intent.swing_weapon = false;
        intent.jump = false;
        auto before = actor.position();
        apply_character_intent(actor, 0.5F, arena.world, intent);
        check(actor.preparing_attack() && actor.position().z < before.z,
              "movement continues while holding a fully prepared attack");
        before = actor.position();
        intent.hold_attack = false;
        intent.release_attack = true;
        apply_character_intent(actor, 0.1F, arena.world, intent);
        check(!actor.preparing_attack() && actor.position() == before && !actor.moving(),
              "releasing preparation locks movement in the same tick");
    }
}

void attack_blocks_locomotion()
{
    Arena arena;
    auto const start = arena.attacker.position();
    lc1::CharacterIntent attack{};
    attack.move = {1, 0};
    attack.gait = lc1::Gait::Sprint;
    attack.jump = true;
    attack.swing_weapon = true;
    apply_character_intent(arena.attacker, 0.1F, arena.world, attack);
    check(arena.attacker.melee().sequence() == 1, "movement input still allows an attack");
    check(arena.attacker.position() == start && !arena.attacker.running() &&
              !arena.attacker.moving(),
          "an attack immediately blocks movement, sprinting and jumping");

    attack.swing_weapon = false;
    attack.jump = false;
    apply_character_intent(arena.attacker, 0.2F, arena.world, attack);
    check(arena.attacker.position() == start, "movement is blocked during the active swing");
    apply_character_intent(arena.attacker, 0.25F, arena.world, attack);
    check(arena.attacker.position() == start, "movement is blocked through recovery");
    apply_character_intent(arena.attacker, 0.1F, arena.world, attack);
    check(arena.attacker.position().x > start.x && arena.attacker.running() &&
              arena.attacker.moving(),
          "movement resumes after recovery without waiting for the attack cooldown");

    Arena airborne;
    lc1::Character falling{airborne.world, {.position = {0, 2, 0}}, config(3, &airborne.weapon)};
    auto const height = falling.position().y;
    attack.swing_weapon = true;
    apply_character_intent(falling, 0.1F, airborne.world, attack);
    check(falling.position().x == 0 && falling.position().y < height,
          "attack movement lock preserves gravity");
}

void gameplay_controls_attack_duration()
{
    Arena arena;
    for (float duration : {0.2F, 1.2F, 3.7F}) {
        auto setup = config(3, &arena.weapon);
        lc1::AnimationMotion profile{.attack_start = lc1::combat::windup,
                                     .attack_end = lc1::combat::active_end};
        for (auto action : {lc1::CharacterAnimation::Idle, lc1::CharacterAnimation::Walk,
                            lc1::CharacterAnimation::Sprint})
            profile.clips[static_cast<std::size_t>(action)] = {
                .duration = 1, .speed_from = 2, .speed_to = 2};
        profile.clips[static_cast<std::size_t>(lc1::CharacterAnimation::Attack)].duration =
            duration;
        setup.animation_motion = profile;
        lc1::Character actor{arena.world, {}, setup};
        lc1::CharacterIntent intent{};
        intent.move = {1, 0};
        intent.swing_weapon = true;
        apply_character_intent(actor, 0, arena.world, intent);
        // The weapon sets the minimum swing duration.
        float const expected = std::max(duration, lc1::combat::swing_duration);
        apply_character_intent(actor, expected * 0.75F, arena.world, intent);
        check(actor.position().x == 0 && std::abs(actor.melee().progress() - 0.75F) < 0.0001F,
              "movement lock and progress follow the slower gameplay duration");
        check(actor.melee().sequence() == 1, "held attack cannot restart an unfinished animation");
        intent.swing_weapon = false;
        apply_character_intent(actor, expected * 0.25F + 0.001F, arena.world, intent);
        apply_character_intent(actor, 0.01F, arena.world, intent);
        check(actor.position().x > 0 && actor.melee().progress() == 1,
              "movement resumes after the complete animation, independent of its duration");
    }
    lc1::MeleeWeapon quick{1002, {.attack = 10, .range = 1.5F, .attack_duration = 0.2F}};
    lc1::Character actor{arena.world, {}, config(4, &quick)};
    apply_character_intent(actor, 0.1F, arena.world, {.swing_weapon = true});
    check(std::abs(actor.melee().progress() - 0.5F) < 0.0001F,
          "short weapon attacks do not inherit a fixed minimum attack time");
}

void attack_timing_and_deduplication()
{
    Arena arena;
    arena.swing();
    arena.step(0.1F);
    check(arena.target.health().current() == arena.target.health().maximum(),
          "windup does not deal damage");
    arena.step(0.15F);
    check(arena.target.health().current() == arena.target.health().maximum() - 10,
          "active sword sweep damages its target");
    arena.step(0.02F);
    lc1::resolve_melee(arena.attacker, arena.characters, arena.world);
    check(arena.target.health().current() == arena.target.health().maximum() - 10,
          "one swing hits each target at most once");
    arena.swing();
    check(arena.attacker.melee().sequence() == 1, "cooldown rejects repeated attack requests");
    arena.step(2);
    arena.swing();
    arena.step(0.3F);
    check(arena.target.health().current() == arena.target.health().maximum() - 20 &&
              arena.attacker.melee().sequence() == 2,
          "a later swing can hit the same target again");

    Arena long_tick;
    long_tick.swing();
    long_tick.step(1);
    check(long_tick.target.health().current() == long_tick.target.health().maximum() - 10,
          "a tick spanning the complete active window still detects the swing");
    Arena interrupted;
    interrupted.swing();
    interrupted.attacker.take_damage(1);
    interrupted.step(1);
    check(interrupted.target.health().current() == interrupted.target.health().maximum(),
          "being hit cancels pending damage");

    auto punch = [](float distance) {
        lc1::Continent world{terrain({})};
        auto fighter = config(1);
        fighter.settings.unarmed_damage = 4;
        fighter.settings.unarmed_reach = 0.8F;
        lc1::Character attacker{world, {}, fighter};
        lc1::Character target{world, {.position = {0, 0, -distance}}, config(2)};
        std::array targets{&attacker, &target};
        apply_character_intent(
            attacker, 0, world,
            {.swing_weapon = true, .attack_direction = lc1::AttackDirection::Thrust});
        for (int i = 0; i < 12; ++i) {
            attacker.update(0.05F, world);
            lc1::resolve_melee(attacker, targets, world);
        }
        return target.health().maximum() - target.health().current();
    };
    check(punch(0.9F) == 4, "an unarmed strike deals configured damage once at close range");
    check(punch(1.5F) == 0, "an unarmed strike misses beyond arm's reach");
}

void frame_rates_and_multiple_targets()
{
    for (float const delta : {1.0F / 30.0F, 1.0F / 60.0F, 1.0F / 144.0F}) {
        Arena arena;
        arena.swing();
        for (float elapsed = 0; elapsed < 0.6F; elapsed += delta)
            arena.step(delta);
        check(arena.target.health().current() == arena.target.health().maximum() - 10,
              "30, 60 and 144 Hz all produce one hit for the same swing");
    }
    Arena arena;
    lc1::Character other{arena.world, {.position = {0.1F, 0, -1}}, config(3)};
    std::array targets{&arena.attacker, &arena.target, &other};
    arena.swing();
    for (auto *character : targets)
        character->update(0.3F, arena.world);
    for (auto *character : targets)
        lc1::resolve_melee(*character, targets, arena.world);
    check(arena.target.health().current() == arena.target.health().maximum() - 10 &&
              other.health().current() == other.health().maximum() - 10,
          "one swing can hit several intersecting characters");
    lc1::Party party{1, 1};
    auto friendly_attacker_config = config(4, &arena.weapon);
    friendly_attacker_config.party = &party;
    auto friendly_target_config = config(5);
    friendly_target_config.party = &party;
    lc1::Character friendly_attacker{arena.world, {}, std::move(friendly_attacker_config)};
    lc1::Character friendly_target{
        arena.world, {.position = {0, 0, -1}}, std::move(friendly_target_config)};
    std::array friends{&friendly_attacker, &friendly_target};
    lc1::CharacterIntent attack{};
    attack.swing_weapon = true;
    apply_character_intent(friendly_attacker, 0.3F, arena.world, attack);
    lc1::resolve_melee(friendly_attacker, friends, arena.world);
    check(friendly_target.health().current() == friendly_target.health().maximum() - 10,
          "same-party characters can be damaged by friendly fire");
    arena.attacker.take_damage(1000);
    auto const sequence = arena.attacker.melee().sequence();
    arena.swing();
    arena.step(3);
    check(arena.attacker.melee().sequence() == sequence &&
              arena.target.health().current() == arena.target.health().maximum() - 10,
          "a dead armed character cannot accept or resolve an attack");
}

void geometry_and_occlusion()
{
    for (auto const position : {glm::vec3{0, 0, -3}, glm::vec3{0, 0, 1.2F}, glm::vec3{1.2F, 0, -1},
                                glm::vec3{0, 4, -1}}) {
        Arena arena{{}, position};
        arena.swing();
        arena.step(0.3F);
        check(arena.target.health().current() == arena.target.health().maximum(),
              "out-of-range, behind, side and other-floor targets are not hit");
    }
    Arena wall{{{{-2, 0, -0.65F}, {2, 3, -0.55F}}}};
    wall.swing();
    wall.step(0.3F);
    check(wall.target.health().current() == wall.target.health().maximum(),
          "a thin solid wall blocks sword damage");
    Arena decoration{{{{-2, 0, -0.65F}, {2, 3, -0.55F}, lc1::ContinentSurface::Stone, false}}};
    decoration.swing();
    decoration.step(0.3F);
    check(decoration.target.health().current() == decoration.target.health().maximum() - 10,
          "non-solid decoration does not block a sword");
    Arena turned{{}, {1, 0, 0}};
    turned.attacker.set_body_yaw(-90);
    turned.swing();
    turned.step(0.3F);
    check(turned.target.health().current() == turned.target.health().maximum() - 10,
          "sword sweep follows the attacker's body heading");
}

void visual_reactions()
{
    lc1::CharacterBody const body{};
    auto const head = glm::vec4{0, body.height, 0, 1};
    auto const rest = lc1::character_reaction_transform(false, 0.6F, body);
    auto const hit = lc1::character_reaction_transform(false, 0.15F, body);
    auto const falling = lc1::character_reaction_transform(true, 0.3F, body);
    auto const down = lc1::character_reaction_transform(true, 0.6F, body);
    check(glm::distance(glm::vec3{rest * head}, glm::vec3{head}) < 0.001F,
          "completed hit animation returns upright");
    check((hit * head).z > 0.2F, "hit animation visibly recoils backwards");
    check((falling * head).y < body.height && (falling * head).z < -0.5F,
          "death animation passes through an intermediate falling pose");
    check(std::abs((down * head).y - body.half_width) < 0.001F, "death ends lying on the ground");
    check(down == lc1::character_reaction_transform(true, 100, body),
          "death holds its final pose instead of looping or standing up");
}
} // namespace tests
