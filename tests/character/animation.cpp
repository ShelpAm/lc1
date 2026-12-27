#include "cases.hpp"
#include "character-input.hpp"
#include "character/fixture.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/model-state.hpp"
#include "lc1/tangent-space.hpp"
#include <algorithm>
#include <limits>
#include <utility>

namespace tests {
void resident_appearance()
{
    auto const world = make_world();
    auto const position = lc1::scene::Transform{.position = world.spawn()};
    lc1::CharacterInit init{.keyid = 19, .gender = lc1::Gender::Male, .age = 25};
    init.model.path = "builtin:resident/hunter";
    init.model.move_animation = "Walk";
    lc1::Character const first{world, position, init};
    lc1::Character const reloaded{world, position, init};
    auto const &appearance = first.shared_model_config();
    check(first.model_config() == init.model && appearance->move_animation.value() == "Walk",
          "choosing a portrait preserves the save model and authored clips");
    check(appearance == first.shared_model_config() &&
              *appearance == *reloaded.shared_model_config(),
          "a resident reuses the same appearance across snapshots and reloads");
    init.gender = lc1::Gender::Female;
    lc1::Character const other{world, position, init};
    check(appearance->path.value() != other.shared_model_config()->path.value(),
          "the same outfit can carry different portraits");
    init.gender = lc1::Gender::Male;
    init.age = 70;
    lc1::Character const elder{world, position, init};
    check(appearance->path.value() != elder.shared_model_config()->path.value(),
          "an older resident uses a different portrait from a young adult");
    init.model.path = appearance->path.value();
    lc1::Character const assigned{world, position, init};
    check(assigned.shared_model_config()->path.value() == init.model.path.value(),
          "an explicit portrait takes precedence over age");
    init.model.path = "builtin:resident/horse";
    lc1::Character const horse{world, position, init};
    check(horse.shared_model_config()->path.value() == init.model.path.value(),
          "the mount has no human portrait");
}

void villager_activity()
{
    using lc1::CharacterAnimation;
    auto const world = make_world();
    lc1::MeleeWeapon weapon{1001, {.attack = 10, .range = 1.5F}};
    lc1::AnimationMotion motion{.attack_start = 0.25F, .attack_end = 0.5F};
    auto &clips = motion.clips;
    clips[static_cast<std::size_t>(CharacterAnimation::Idle)] = {.duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::Walk)] = {
        .duration = 1, .speed_from = 2, .speed_to = 2};
    clips[static_cast<std::size_t>(CharacterAnimation::Sprint)] = {
        .duration = 1, .speed_from = 4, .speed_to = 4};
    clips[static_cast<std::size_t>(CharacterAnimation::WalkStart)] = {
        .duration = 0.5F, .speed_to = 2, .next = CharacterAnimation::Walk, .next_phase = 0.5F};
    clips[static_cast<std::size_t>(CharacterAnimation::WalkToSprint)] = {

        .duration = 0.5F, .speed_from = 2, .speed_to = 4, .next = CharacterAnimation::Sprint};
    clips[static_cast<std::size_t>(CharacterAnimation::TurnLeft90)] = {.duration = 0.5F,
                                                                       .turn = 90};
    clips[static_cast<std::size_t>(CharacterAnimation::Attack)] = {.duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::HitReact)] = {.duration = 1};
    clips[static_cast<std::size_t>(CharacterAnimation::Death)] = {.duration = 2};
    lc1::CharacterInit config{};
    config.main_hand = &weapon;
    config.animation_motion = motion;
    lc1::Character villager{world, {.position = world.spawn()}, config};
    auto const expect_clip = [&](CharacterAnimation clip, float seconds, std::string_view message) {
        auto const animation = villager.timed_animation();
        check(animation && animation->clip == clip && near(animation->seconds, seconds), message);
        check(near(animation->sample_time(3.F), seconds / motion[clip].duration * 3.F),
              "unrelated client clip duration follows gameplay phase");
    };

    auto const spawn = villager.position();
    lc1::CharacterIntent turn{};
    turn.body_direction = glm::vec3{-1, 0, 0};
    apply_character_intent(villager, 0.25F, world, turn);
    expect_clip(CharacterAnimation::TurnLeft90, 0.25F, "in-place turn follows the clip clock");
    check(near(villager.body_yaw(), 45) && near(villager.position(), spawn),
          "a half-complete turn rotates without translating");
    apply_character_intent(villager, 0.25F, world, turn);

    lc1::CharacterIntent movement{};
    movement.move = {-1, 0};
    movement.face_movement = true;
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::WalkStart, 0.25F, "idle transitions through walk start");
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::Walk, 0.5F, "walk starts at its configured phase");
    movement.gait = lc1::Gait::Sprint;
    apply_character_intent(villager, 0.75F, world, movement);
    expect_clip(CharacterAnimation::WalkToSprint, 0.25F,
                "sprint starts at the next cycle boundary");
    apply_character_intent(villager, 0.25F, world, movement);
    expect_clip(CharacterAnimation::Sprint, 0, "sprint transition completes");

    lc1::CharacterIntent swing{};
    swing.swing_weapon = true;
    apply_character_intent(villager, 0, world, swing);
    expect_clip(CharacterAnimation::Attack, 0, "a swing overrides locomotion");
    villager.take_damage(1);
    auto const hit_position = villager.position();
    apply_character_intent(villager, 0.5F, world, movement);
    expect_clip(CharacterAnimation::HitReact, 0.5F, "a hit interrupts the swing");
    check(near(villager.position(), hit_position), "hit reaction locks locomotion");
    villager.take_damage(villager.health().maximum());
    apply_character_intent(villager, 3, world, movement);
    expect_clip(CharacterAnimation::Death, motion[CharacterAnimation::Death].duration,
                "death keeps its final frame");
}

std::vector<lc1::Vertex> triangle()
{
    return {
        {.position = {0, 0, 0}, .normal = {0, 0, 1}, .uv = {0, 0}},
        {.position = {1, 0, 0}, .normal = {0, 0, 1}, .uv = {1, 0}},
        {.position = {0, 1, 0}, .normal = {0, 0, 1}, .uv = {0, 1}},
    };
}

void model_node_transforms()
{
    auto vertices = triangle();
    std::vector<std::uint32_t> indices{0, 1, 2};
    lc1::generate_tangents(vertices, indices);
    auto const rotation = glm::angleAxis(glm::radians(-90.0F), glm::vec3{1, 0, 0});
    lc1::scene::ModelDefinition::Source const model{
        std::vector<lc1::scene::Mesh>{lc1::scene::Mesh{vertices, indices}},
        {{.name = "Import",
          .transform = {.translation = {1, 2, 3}, .rotation = rotation, .scale = {2, 3, 4}}},
         {.name = "Geometry", .parent_index = 0, .mesh_index = 0}}};
    lc1::scene::ModelState const instance{model.definition()};
    auto const draws = instance.mesh_placements();
    check(draws.size() == 1 && draws[0].mesh == 0, "import root expands its mesh child");
    auto const &matrix = draws[0].model_matrix;
    check(near(glm::vec3{matrix * glm::vec4{model.vertices(0)[0].position, 1}}, {1, 2, 3}) &&
              near(glm::vec3{matrix * glm::vec4{model.vertices(0)[1].position, 1}}, {3, 2, 3}) &&
              near(glm::vec3{matrix * glm::vec4{model.vertices(0)[2].position, 1}}, {1, 2, 0}),
          "import root applies unit, axis and origin correction once through the hierarchy");
    check(std::ranges::equal(model.vertices(0), vertices) &&
              std::ranges::equal(model.indices(0), indices),
          "node transforms preserve authored positions, normals, tangents, UVs and winding");
    lc1::scene::ModelState mirrored{model.definition()};
    mirrored.set_local_transform(0, {.rotation = rotation, .scale = {-2, 3, 4}});
    check(glm::determinant(glm::mat3{mirrored.mesh_placements()[0].model_matrix}) < 0,
          "reflection remains in the draw matrix for normal and front-face handling");
    check(instance.local_transforms()[0].scale == glm::vec3{2, 3, 4},
          "instance correction does not mutate another instance or the shared asset");
    rejects([&] { mirrored.set_local_transform(0, {.scale = {1, 0, 1}}); },
            "singular node correction is rejected");
    rejects([] { lc1::scene::ModelDefinition::Source invalid{triangle(), {0, 1, 9}}; },
            "invalid model indices are rejected");
}

void remiel_point_input()
{
    auto const world = make_world();
    lc1::CharacterInit config{.keyid = 44};
    config.control_style = lc1::ControlStyle::Gestures;
    lc1::Character character{world, {.position = {0, 0, 0}}, config};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::MouseLeft, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.mouse_enabled = true});
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    check(controller.decide(0).point && !controller.decide(0).swing_weapon,
          "Remiel left click requests pointing instead of weapon use");
    controls.point_direction = glm::normalize(glm::vec3{1, 1, -1});
    character.update(0, world);
    check(character.pointing() && near(character.point_direction(), controls.point_direction),
          "camera direction including pitch reaches character pointing state");
    controls = lc1::PlayerCharacterController::read_input(input, {.mouse_enabled = false});
    character.update(0, world);
    check(!character.pointing(), "mouse capture gate clears held pointing");
    controls = {};
    character.update(0, world);
    check(!character.pointing(), "released input restores the hand");
}

void remiel_secondary_motion()
{
    lc1::scene::ModelDefinition model{
        0,
        {{.name = "Root"},
         {.name = "左胸", .parent_index = 0, .transform = {.translation = {1, 2, 0}}},
         {.name = "右胸", .parent_index = 0, .transform = {.translation = {-1, 2, 0}}},
         {.name = "左胸補助", .parent_index = 0},
         {.name = "右胸補助", .parent_index = 0}}};
    auto simulate = [&](float dt, float scale) {
        lc1::scene::ModelState pose{model};
        lc1::RemielMotion motion{model};
        auto world = glm::scale(glm::mat4{1}, glm::vec3{scale});
        motion.update(pose, world, dt, false, false, false, {0, 0, -1}, 0);
        world[3].x = scale * 0.01F;
        motion.restore(pose);
        motion.update(pose, world, dt, false, false, false, {0, 0, -1}, 0);
        auto const displaced = pose.local_transforms()[1].translation.x;
        check(displaced < 1, "chest initially lags behind body movement");
        check(pose.local_transforms()[3].translation.x < 0,
              "weighted auxiliary joint follows the soft tissue");
        bool overshot = false;
        for (int i = 0; i < static_cast<int>(5 / dt); ++i) {
            motion.restore(pose);
            motion.update(pose, world, dt, false, false, false, {0, 0, -1}, 0);
            auto const x = pose.local_transforms()[1].translation.x;
            overshot = overshot || x > 1.0001F;
            check(std::abs(x - 1) <= 0.7501F, "secondary motion stays within its local bound");
        }
        check(overshot && near(pose.local_transforms()[1].translation.x, 1),
              "underdamped motion rebounds and settles at rest");
        auto const before = pose.local_transforms()[1].translation;
        motion.restore(pose);
        motion.update(pose, world, 0, false, false, false, {0, 0, -1}, 0);
        check(near(before, pose.local_transforms()[1].translation),
              "zero delta preserves the pose");
        world[3].x += scale * 100;
        motion.restore(pose);
        motion.update(pose, world, dt, false, false, false, {0, 0, -1}, 0);
        check(near(pose.local_transforms()[1].translation.x, 1), "teleports reset spring inertia");
        return displaced;
    };
    auto const normal = simulate(1.0F / 60, 1);
    check(near(normal, simulate(1.0F / 60, 100)), "giant scale preserves relative softness");
    simulate(1.0F / 30, 1);
    simulate(1.0F / 144, 1);
}

void leg_height_proportions()
{
    lc1::scene::ModelDefinition model{
        0,
        {{.name = "Import", .transform = {.scale = {2, 2, 2}}},
         {.name = "腰", .parent_index = 0, .transform = {.translation = {0, 10, 0}}},
         {.name = "下半身", .parent_index = 1},
         {.name = "Foot", .parent_index = 2, .transform = {.translation = {0, -10, 0}}},
         {.name = "Head", .parent_index = 1, .transform = {.translation = {0, 5, 0}}}}};
    lc1::scene::ModelState pose{model};
    lc1::scene::ModelState const other{model};
    lc1::apply_remiel_leg_height(pose, 2, 0);
    auto const matrices = pose.model_matrices();
    check(near(glm::vec3{matrices[3][3]}, {0, 0, 0}) &&
              near(glm::vec3{matrices[1][3]}, {0, 40, 0}) &&
              near(glm::vec3{matrices[4][3]}, {0, 50, 0}),
          "leg height stretches around the feet and raises the upper body in imported coordinates");
    check(near(glm::length(glm::vec3{matrices[4][1]}), 2) &&
              near(glm::length(glm::vec3{matrices[2][0]}), 2) &&
              near(other.local_transforms()[1].translation.y, 10),
          "leg height preserves torso proportions, lower-body width and other model instances");
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    rejects([&] { character.set_proportions(world, {.scale = 0}); }, "zero body scale is rejected");
    rejects(
        [&] {
            character.set_proportions(
                world, {.leg_height_scale = std::numeric_limits<float>::quiet_NaN()});
        },
        "nonfinite leg scale is rejected");
    check(character.proportions() == lc1::CharacterProportions{},
          "invalid proportions leave the character unchanged");

    check(character.set_proportions(world, {.scale = 2, .leg_height_scale = 1.5F}),
          "resizing succeeds when the complete body fits");
    auto const accepted = character.proportions();
    auto const feet = character.position();
    check(!character.set_proportions(world, {.scale = 20}), "growth into a nearby wall is refused");
    check(character.proportions() == accepted && character.position() == feet,
          "blocked growth preserves both proportions and feet");
    character.update(1.0F / 60, world);
    character.move(world, {0.1F, 0, 0});
    check(character.set_proportions(world, {.scale = 0.5F}), "shrinking remains possible");

    lc1::Character edge{world, {.position = {15.5F, 0, 0}}, {}};
    check(!edge.set_proportions(world, {.scale = 2}),
          "growth beyond the continent boundary is refused");
    edge.update(1.0F / 60, world);

    auto data = make_world_data();
    data.blocks.push_back({{-2, 2, -2}, {2, 2.2F, 2}});
    lc1::Continent covered{std::move(data)};
    lc1::Character under_roof{covered, {.position = {0, 0, 0}}, {}};
    check(!under_roof.set_proportions(covered, {.leg_height_scale = 2}),
          "leg growth into a ceiling is refused");
    under_roof.update(1.0F / 60, covered);

    lc1::Character crouched{covered, {.position = {0, 0, 0}}, {}, {}, {}, 1};
    check(crouched.set_proportions(covered, {.scale = 1.2F}),
          "resizing uses the current crouched collision height");
    crouched.update(1.0F / 60, covered);
}
} // namespace tests

int main(int argc, char **argv)
{
    if (argc == 2 && std::string_view{argv[1]} == "--villager-activity")
        return tests::run_case("villager_locomotion", tests::villager_activity);
    return tests::run(tests::cases, argc, argv);
}
