#include "character-input.hpp"
#include "character/fixture.hpp"
#include "lc1/game/actions.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-character-controller.hpp"
#include "lc1/game/player/player-motion.hpp"
#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>

namespace tests {
void crouching()
{
    auto data = make_world_data();
    data.blocks.push_back({{1, 1.55F, -1}, {4, 1.7F, 1}});
    lc1::Continent world{std::move(data)};
    lc1::Character character{world, {.position = {0, 0, 0}}, {.keyid = 44}};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::LeftControl, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    character.update(0.2F, world);
    check(near(character.posture().crouch(), 0.5F) && character.height() < 1.8F &&
              character.eye_position().y < 1.65F,
          "held Ctrl starts a gradual crouch and lowers the eyes");
    controls.crouch = false;
    character.update(0.1F, world);
    check(near(character.posture().crouch(), 0.25F),
          "release reverses a partial crouch without jumping to its endpoint");
    controls.crouch = true;
    character.update(0.4F, world);
    check(near(character.height(), 1.44F) && near(character.body().height, 1.8F),
          "crouching changes collision height while retaining the standing definition");
    controls.jump = true;
    controls.gait = lc1::Gait::Sprint;
    character.update(0.1F, world);
    check(character.on_ground() && !character.running(),
          "crouching prevents jumping and sprinting");
    controls = {};
    controls.crouch = true;
    character.move(world, {2, 0, 0});
    controls.crouch = false;
    for (int tick = 0; tick < 60; ++tick)
        character.update(1.0F / 60, world);
    check(character.posture().crouch() > 0 && character.height() <= 1.55F,
          "releasing Ctrl cannot stand through a low ceiling");
    character.move(world, {-2, 0, 0});
    character.update(0.4F, world);
    check(near(character.posture().crouch(), 0) && near(character.height(), 1.8F),
          "leaving the ceiling allows the character to finish standing");
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = false});
    check(!controls.crouch, "UI keyboard capture gates held Ctrl");
}

void jumping()
{
    auto const world = make_world();
    auto make_character = [&] { return lc1::Character{world, {.position = world.spawn()}, {}}; };
    auto character = make_character();
    check(character.on_ground(), "spawn starts grounded");
    character.request_jump();
    apply_character_intent(character, 0.0F, world, {});
    check(character.on_ground(), "zero-time update does not start a jump");
    apply_character_intent(character, 0.01F, world, {});
    check(!character.on_ground() && character.position().y > 0.0F, "jump leaves the ground");
    float const airborne_height = character.position().y;
    character.walk(0.01F, world, {1, 0, 0}, false, true);
    check(near(character.position().y, airborne_height), "walking preserves jump height");
    check(character.position().x > world.spawn().x, "walking works while airborne");
    character.move(world, {10, 0, 0});
    check(character.position().x < 4.701F, "jump retains ground-plane obstacle blocking");
    character.request_jump();
    apply_character_intent(character, 0.01F, world, {});
    float const expected_height =
        std::sqrt(2.0F * lc1::gravityf * 0.5F) * 0.02F - 0.5F * lc1::gravityf * 0.02F * 0.02F;
    check(near(character.position().y, expected_height), "airborne request cannot double jump");
    for (int i = 0; i < 200; ++i)
        apply_character_intent(character, 0.01F, world, {});
    check(character.on_ground() && character.position().y == 0.0F, "landing clamps to ground");
    apply_character_intent(character, 0.1F, world, {});
    check(character.position().y == 0.0F, "landing clears falling velocity");
    character.request_jump();
    apply_character_intent(character, 0.01F, world, {});
    check(near(character.position().y, airborne_height), "subsequent jump has the same impulse");

    for (float const step : {1.0F / 30.0F, 1.0F / 60.0F, 1.0F / 144.0F}) {
        auto jumper = make_character();
        jumper.request_jump();
        float peak = 0.0F;
        for (int i = 0; i < 300; ++i) {
            apply_character_intent(jumper, step, world, {});
            peak = std::max(peak, jumper.position().y);
        }
        check(std::abs(peak - 0.5F) < 0.002F, "jump height is stable across frame rates");
        check(jumper.on_ground(), "jump lands at each frame rate");
    }
    auto long_frame = make_character();
    apply_character_intent(long_frame, 1.0F, world, {.jump = true});
    check(long_frame.on_ground() && near(long_frame.position().y, 0.0F),
          "a long frame completes the jump without discarding time or repeating the request");
    lc1::Character falling{world, {.position = {0, 12, 0}}, {}};
    apply_character_intent(falling, 0.5F, world, {});
    check(!falling.on_ground() && near(falling.position().y, 12.0F - 0.5F * lc1::gravityf * 0.25F),
          "gravity advances through the full long frame");
    apply_character_intent(falling, 2.0F, world, {});
    check(falling.on_ground() && near(falling.position().y, 0.0F),
          "a long fall lands without passing through the ground");
    rejects([&] { apply_character_intent(character, -1.0F, world, {}); },
            "negative update time is rejected");
    rejects(
        [&] {
            apply_character_intent(character, std::numeric_limits<float>::quiet_NaN(), world, {});
        },
        "nonfinite update time is rejected");

    for (auto mode : {lc1::ViewMode::FirstPerson, lc1::ViewMode::ThirdPerson}) {
        auto player = make_character();
        lc1::PlayerControls controls{.view = {.keyboard_enabled = true, .mode = mode},
                                     .jump = true};
        lc1::PlayerCharacterController controller{controls};
        player.set_controller(&controller);
        player.update(0.01F, world);
        check(!player.on_ground(), "both direct views allow jumping");
        player.set_controller(nullptr);
    }
}

void pose_and_movement()
{
    auto const world = make_world();
    lc1::Character character{world, {.position = world.spawn()}, {}};
    check(near(character.position(), world.spawn()),
          "character starts at the supplied world spawn");
    check(near(character.body_heading(), {0, 0, -1}) &&
              near(character.look_direction(), {0, 0, -1}),
          "initial body and look face -Z");
    character.set_body_yaw(450.0F);
    check(near(character.body_heading(), {-1, 0, 0}), "body yaw wraps and uses +Y rotation");
    character.set_look_angles(-90.0F, 100.0F);
    check(near(character.look_yaw(), -85) && near(character.look_pitch(), 89),
          "relative look angles have head limits");
    check(near(glm::length(character.look_direction()), 1) &&
              near(glm::length(character.right()), 1),
          "look basis remains normalized near vertical pitch");

    auto const body = character.body_heading();
    character.move(world, {10, 0, 3});
    check(near(character.position(), {4.7F, 0, 5}), "displacement sweeps and slides at a wall");
    check(near(character.body_heading(), body), "moving does not silently turn the body");
    auto const matrix = character.transform().model_matrix();
    check(near(glm::vec3{matrix * glm::vec4{0, 0, 0, 1}}, character.position()),
          "drawing and collision use the same world position");
    check(near(glm::vec3{matrix * glm::vec4{0, 0, -1, 0}}, body),
          "drawing and body heading use the same rotation");
    check(near(character.eye_position(), character.position() + glm::vec3{0, 1.65F, 0}),
          "eye height stays relative to the resolved feet position");

    lc1::Character walker{world, {.position = world.spawn()}, {}};
    walker.set_look_angles(0, 89);
    walker.walk(0.1F, world, walker.look_direction(), false, true);
    check(near(walker.position(), world.spawn() + glm::vec3{0, 0, -walker.walk_speed() * 0.1F} *
                                                      std::cos(glm::radians(89.0F))),
          "walk discards vertical direction and preserves analog magnitude");
    walker.walk(0.1F, world, {0, 0, -1}, true, true);
    check(near(walker.position().y, 0), "running cannot make the ground character fly");

    lc1::Character configured{world,
                              {.position = {0, 0, 0}},
                              {.level = 31, .base_walk_speed = 8, .run_speed_bonus = 6},
                              {.eye_height = 1.2F}};
    configured.walk(0.1F, world, {0, 0, -0.5F}, false, true);
    float const expected_walk_speed = 8.0F;
    check(near(configured.position(), {0, 0, -expected_walk_speed * 0.05F}) &&
              near(configured.eye_position().y, 1.2F),
          "configured base walking speed is independent of agility and preserves body eye height");
    auto const walking_position = configured.position();
    configured.walk(0.1F, world, {0, 0, -1}, true, true);
    check(near(configured.position(),
               walking_position + glm::vec3{0, 0, -(expected_walk_speed + 6.0F) * 1.1F * 0.1F}),
          "level 31 adds ten percent to the configured running speed");
    auto const fast = lc1::CharacterLevel{1001}.pace_multiplier();
    auto const faster = lc1::CharacterLevel{2001}.pace_multiplier();
    check(fast > 1.2F && faster > fast && faster - fast < fast - 1.F,
          "high levels keep gaining speed beyond twenty percent with diminishing returns");

    for (float invalid :
         {-1.0F, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        rejects([&] { lc1::Character bad{world, {}, {.base_walk_speed = invalid}}; },
                "invalid base walking speed is rejected");
        rejects([&] { lc1::Character bad{world, {}, {.run_speed_bonus = invalid}}; },
                "invalid running bonus is rejected");
    }

    auto const before = character.position();
    rejects([&] { character.move(world, {0, 1, 0}); }, "ground move rejects vertical displacement");
    rejects([&] { character.walk(-1, world, {1, 0, 0}, false, true); },
            "negative time is rejected");
    rejects([&] { character.set_look_angles(std::numeric_limits<float>::quiet_NaN(), 0); },
            "non-finite look input is rejected");
    check(near(character.position(), before), "invalid input leaves position unchanged");
    rejects([&] { lc1::Character blocked{world, {.position = {5, 0, 0}}, {}}; },
            "obstructed character spawn is rejected");
    rejects([&] { lc1::Character scaled{world, {.scale = {2, 2, 2}}, {}}; },
            "visual unit correction cannot silently scale a collision body");
    rejects([&] { lc1::Character invalid{world, {}, {}, {.height = 0}}; },
            "invalid body configuration is rejected");
}

void stride_speed()
{
    auto const world = make_world();
    lc1::CharacterInit init{.level = 31, .base_walk_speed = 2, .run_speed_bonus = 3};
    lc1::Character fixed{world, {}, init};
    auto const reference = fixed.player_motion();
    lc1::CharacterProportions const larger{.scale = 8, .leg_height_scale = 8};
    check(fixed.set_proportions(world, larger) && near(fixed.walk_speed(), reference.walk) &&
              near(fixed.run_speed(), reference.run) &&
              near(fixed.sprint_speed(), reference.sprint),
          "characters without a stride scale keep their speeds when resized");

    init.stride_scale = .125F;
    lc1::Character walker{world, {}, init};
    check(near(walker.walk_speed(), .25F * reference.walk) && walker.set_proportions(world, larger),
          "one eighth of the stride gives one quarter of the ground speed");
    auto const limits = walker.player_motion();
    check(near(limits.walk, 4.F * reference.walk) && near(limits.run, 4.F * reference.run) &&
              near(limits.sprint, 4.F * reference.sprint),
          "an eightfold stride quadruples all gait speeds including sprint and agility bonuses");
    for (auto [gait, speed] :
         {std::pair{lc1::Gait::Walk, limits.walk}, std::pair{lc1::Gait::Run, limits.run},
          std::pair{lc1::Gait::Sprint, limits.sprint}}) {
        auto const start = walker.position();
        apply_character_intent(walker, .1F, world, {.move = {0, -1}, .gait = gait});
        check(near(walker.position(), start + glm::vec3{0, 0, -.1F * speed}),
              "ground travel matches the speed supplied to prediction");
    }
    for (float invalid : {0.F, -1.F, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()})
        rejects([&] { lc1::Character bad{world, {}, {.stride_scale = invalid}}; },
                "invalid stride scale is rejected");
}

void height_and_support()
{
    auto data = make_world_data();
    data.origin = {-32.0F, -32.0F};
    data.tile_size = 16.0F;
    data.tiles = std::vector(4, std::vector<lc1::TileData>(4));
    data.spawn = {0.0F, 0.0F, 0.0F};
    data.blocks.clear();
    // A quadratic hillside, starting at x=0 and rising to 8 m at x=16.
    data.hills = {{{16, 0}, 16, 8}};
    lc1::Continent const world{std::move(data)};

    auto const slope = world.exterior({8.0F, 0.0F});
    check(slope && near(slope->height, 2.0F), "terrain surface follows the authored hill");
    check(slope->normal.y < 0.999F && slope->normal.x < 0.0F,
          "terrain normal points uphill from the rising slope");

    auto const support = lc1::WorldCollision{world}.support_below({8.0F, 2.5F, 0.0F}, 1.0F);
    check(support && near(support->height, 2.0F), "support query finds the slope under the feet");
    check(!lc1::WorldCollision{world}.support_below({8.0F, 5.0F, 0.0F}, 1.0F),
          "support query does not snap to a surface farther below than requested");

    lc1::Character walker{world, {.position = {0.0F, 0.0F, 0.0F}}, {.base_walk_speed = 4}};
    check(walker.on_ground() && near(walker.position().y, 0.0F),
          "character spawns on the sampled ground height");

    lc1::Character slightly_above{world, {.position = {0.0F, 0.2F, 0.0F}}, {}};
    check(slightly_above.on_ground() && near(slightly_above.position().y, 0.0F),
          "spawn within step range snaps down to the support surface");

    lc1::Character airborne{world, {.position = {0.0F, 5.0F, 0.0F}}, {}};
    check(!airborne.on_ground() && near(airborne.position().y, 5.0F),
          "spawning in the air is allowed and does not fail construction");
    for (int frame = 0; frame < 300; ++frame)
        apply_character_intent(airborne, 1.0F / 60.0F, world, {});
    check(airborne.on_ground() && near(airborne.position().y, 0.0F),
          "an airborne character falls and lands on the sampled ground");
    for (int frame = 0; frame < 30; ++frame) {
        walker.walk(0.1F, world, {1.0F, 0.0F, 0.0F}, false, true);
        apply_character_intent(walker, 0.1F, world, {});
    }
    check(walker.position().y > 2.0F && walker.on_ground(),
          "grounded character follows a rising terrain surface");
    float const uphill_height = walker.position().y;

    for (int frame = 0; frame < 30; ++frame) {
        walker.walk(0.1F, world, {-1.0F, 0.0F, 0.0F}, false, true);
        apply_character_intent(walker, 0.1F, world, {});
    }
    check(walker.position().y < uphill_height && walker.on_ground(),
          "grounded character follows a descending terrain surface");

    auto platform_data = make_world_data();
    platform_data.blocks.clear();
    platform_data.blocks.push_back(
        {{0.0F, 0.0F, -5.0F}, {10.0F, 3.0F, 5.0F}, lc1::ContinentSurface::Stone, true, true});
    lc1::Continent const platform_world{std::move(platform_data)};
    lc1::Character on_platform{platform_world, {.position = {5.0F, 3.0F, 0.0F}}, {}};
    check(on_platform.on_ground() && near(on_platform.position().y, 3.0F),
          "character can spawn on a walkable block top");
    auto const beneath =
        lc1::WorldCollision{platform_world}.support_below({5.0F, 3.0F, 0.0F}, 0.1F);
    check(beneath && near(beneath->height, 3.0F),
          "block tops participate in the same support query as terrain");
    on_platform.request_jump();
    apply_character_intent(on_platform, 0.01F, platform_world, {});
    check(!on_platform.on_ground() && on_platform.position().y > 3.0F,
          "jumping from a raised platform leaves the platform surface");
    for (int frame = 0; frame < 300; ++frame)
        apply_character_intent(on_platform, 0.01F, platform_world, {});
    check(on_platform.on_ground() && near(on_platform.position().y, 3.0F),
          "jumping on a raised platform lands back on the platform, not world Y=0");
}

void long_frame_platform_motion()
{
    auto data = make_world_data();
    data.blocks = {{{-2, 0, -8}, {2, 0.3F, 0}, lc1::ContinentSurface::Stone, true, true}};
    lc1::Continent const world{std::move(data)};
    lc1::Character long_frame{world, {.position = {0, 0, 2}}, {.base_walk_speed = 4}};
    lc1::Character short_frames{world, {.position = {0, 0, 2}}, {.base_walk_speed = 4}};
    lc1::CharacterIntent const intent{.move = {0, -1}};
    apply_character_intent(long_frame, 1.0F, world, intent);
    for (int i = 0; i < 60; ++i)
        apply_character_intent(short_frames, 1.0F / 60.0F, world, intent);
    check(near(long_frame.position(), {0, 0.3F, 2 - long_frame.walk_speed()}) &&
              long_frame.on_ground(),
          "a long frame walks the full distance and climbs a low platform");
    check(near(long_frame.position(), short_frames.position()),
          "long and short frames agree when crossing a platform edge");
}

void ceiling_collision()
{
    auto data = make_world_data();
    data.blocks = {
        {{-2, 2, -2}, {2, 2.02F, 2}, lc1::ContinentSurface::Stone, true, false},
        {{-2, 1.9F, -2}, {2, 1.95F, 2}, lc1::ContinentSurface::Stone, false, false},
        {{-2, 3, -2}, {2, 3.02F, 2}, lc1::ContinentSurface::Stone, true, false},
    };
    lc1::Continent const world{std::move(data)};
    auto const ceiling = lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, 2.0F, 0.3F);
    check(ceiling && near(*ceiling, 2.0F), "ceiling query finds the nearest solid underside");
    check(!lc1::WorldCollision{world}.ceiling_above({3, 1.8F, 0}, 2.0F, 0.3F),
          "ceiling query excludes a horizontally separated roof");
    check(!lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, 0.1F, 0.3F),
          "ceiling query respects the sweep distance and ignores non-solid decoration");
    check(lc1::WorldCollision{world}.ceiling_above({2.2F, 1.8F, 0}, 0.5F, 0.3F).has_value(),
          "ceiling collision includes partial body footprint overlap");
    rejects([&] { lc1::WorldCollision{world}.ceiling_above({0, 1.8F, 0}, -1.0F, 0.3F); },
            "ceiling query rejects negative sweep distance");

    // Deliberately use one large step: the sweep must not jump through a thin roof.
    lc1::Character character{world, {}, {}, {}, {.max_step_seconds = 1.0}};
    apply_character_intent(character, 0.2F, world, {.jump = true});
    check(character.position().y > 0.0F && character.position().y < 0.2F &&
              lc1::WorldCollision{world}.can_stand(character.position(), character.half_width(),
                                                   character.height()),
          "jump hits a thin ceiling and falls for the remaining time in the same step");
    apply_character_intent(character, 1.0F, world, {});
    check(character.on_ground() && near(character.position().y, 0.0F),
          "ceiling impact does not leave upward velocity or prevent landing");

    lc1::Character edge{world, {.position = {2.2F, 0, 0}}, {}};
    apply_character_intent(edge, 0.2F, world, {.jump = true});
    check(edge.position().y < 0.2F && lc1::WorldCollision{world}.can_stand(
                                          edge.position(), edge.half_width(), edge.height()),
          "the edge of a character's head cannot pass through a roof");
}

void motion_configuration()
{
    auto const world = make_world();
    lc1::Character character{
        world, {}, {}, {}, {.gravity = 4.0F, .jump_height = 2.0F, .max_step_seconds = 1.0}};
    check(near(character.jump_height(), 2.0F), "character exposes its configured jump height");
    apply_character_intent(character, 1.0F, world, {.jump = true});
    check(near(character.position().y, 2.0F) && !character.on_ground(),
          "configured gravity and jump height determine the apex");
    apply_character_intent(character, 1.0F, world, {});
    check(character.on_ground() && near(character.position().y, 0.0F),
          "configured jump returns to the same support");

    lc1::Character crossing_apex{world, {}, {}, {}, {.max_step_seconds = 1.0}};
    apply_character_intent(crossing_apex, 0.6F, world, {.jump = true});
    float const expected =
        std::sqrt(2.0F * lc1::gravityf * 0.5F) * 0.6F - 0.5F * lc1::gravityf * 0.6F * 0.6F;
    check(near(crossing_apex.position().y, expected) && !crossing_apex.on_ground(),
          "a step crossing the apex preserves the ballistic trajectory");
    apply_character_intent(crossing_apex, 0.1F, world, {});
    check(crossing_apex.on_ground(), "descending sweep starts at the apex and reaches the ground");

    for (auto const settings : {
             lc1::CharacterMotionSettings{.gravity = 0.0F},
             lc1::CharacterMotionSettings{.jump_height = -1.0F},
             lc1::CharacterMotionSettings{.max_step_seconds = 0.0},
             lc1::CharacterMotionSettings{.max_step_seconds =
                                              std::numeric_limits<double>::infinity()},
         }) {
        rejects([&] { lc1::Character invalid{world, {}, {}, {}, settings}; },
                "invalid motion configuration is rejected");
    }

    {
        lc1::CharacterBody body;
        glm::vec3 feet{-6, 0, 0};
        std::array bodies{lc1::CharacterObstacle{{12, 0, 0}, .4F, 1.8F}};
        lc1::CharacterGrid grid{bodies, 1};
        lc1::WorldCollision travel{world, {}, {}, nullptr, {}, &grid, true};
        lc1::CharacterMotion walker{travel, body, feet};
        walker.update(.1F, travel, body, feet, {2, 0, 0});
        check(near(feet.x, -5.8F), "a remote walker covers the requested distance");
        grid.publish(0, {{-4.9F, 0, 0}, .4F, 1.8F});
        walker.update(.3F, travel, body, feet, {2, 0, 0});
        check(near(feet.x, -5.6F), "a new obstacle interrupts remote travel before contact");
        grid.publish(0, {{-12, 0, 0}, .4F, 1.8F});
        for (int step = 0; step < 60; ++step)
            walker.update(.1F, travel, body, feet, {2, 0, 0});
        check(near(feet.x, 5.F - body.half_width), "remote travel cannot cross a thin wall");
        walker.update(.1F, travel, body, feet, {});
        walker.request_jump();
        walker.update(.1F, travel, body, feet, {});
        check(!walker.on_ground() && feet.y > 0, "a jump wakes a resting walker");
    }
    {
        glm::vec3 feet{};
        lc1::CharacterBody body;
        lc1::CharacterGrid flat{{}, 1};
        lc1::WorldCollision before{world, {}, {}, nullptr, {}, &flat};
        lc1::CharacterMotion standing{before, body, feet};
        standing.update(.1F, before, body, feet, {});
        lc1::Terrain terrain;
        terrain.edit(world, {{0, 0, 0}, {0, -1, 0}, 1, 10});
        lc1::CharacterGrid changed{{}, 2};
        lc1::WorldCollision after{world, {}, {}, &terrain, {}, &changed};
        standing.update(.1F, after, body, feet, {});
        check(!standing.on_ground() && feet.y < 0,
              "digging under a resting character removes support");
    }

    // Identity and address remain stable while parties, dialogs and registries borrow a character.
    static_assert(!std::is_move_constructible_v<lc1::Character>);
    static_assert(!std::is_move_assignable_v<lc1::Character>);
    static_assert(std::is_same_v<decltype(std::declval<lc1::Character &>().loadout().slots()),
                                 std::map<lc1::EquipmentType, lc1::Equipment *> const &>);
    // Motion itself has no persistent pose borrow and remains independently movable.
    lc1::WorldCollision collision{world};
    lc1::CharacterBody body;
    glm::vec3 position{};
    lc1::CharacterMotion original{collision, body, position};
    original.request_jump();
    original.update(0.1F, collision, body, position, {});
    auto moved = std::move(original);
    moved.update(1.0F, collision, body, position, {});
    check(moved.on_ground() && near(position.y, 0.0F),
          "moving motion state preserves its trajectory");
}

void debug_flight()
{
    auto data = make_world_data();
    data.blocks.push_back({{-10, 2, -10}, {10, 2.05F, 10}});
    lc1::Continent world{std::move(data)};
    lc1::Character character{
        world, {.position = {0, 0, 0}}, {.base_walk_speed = 2, .run_speed_bonus = 3}};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    lc1::PlayerControls controls;
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    devices.on_key(lc1::Key::P, true);
    devices.on_key(lc1::Key::Space, true);
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    character.update(1, world);
    check(character.debug_flying() && !character.on_ground() && character.position().y > 4,
          "P enables flight and held Space ascends through a solid ceiling instead of jumping");
    devices.begin_frame();
    input.update(devices);
    controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    auto const height = character.position().y;
    character.update(1, world);
    check(character.debug_flying() && near(character.position().y, height * 2),
          "holding P does not toggle repeatedly and holding Space keeps ascending");
    controls = {};
    character.update(1, world);
    auto const hover = character.position();
    character.update(1, world);
    check(character.position() == hover,
          "released or UI-gated flight input hovers without gravity");
    controls.view.keyboard_enabled = true;
    controls.movement = {1, 0};
    controls.flight_vertical = -1;
    character.update(2, world);
    check(character.position().x > 5.1F && near(character.position().y, 0),
          "debug flight crosses walls and descends through ceilings without a collision volume");
    for (auto const multiplier : {0.1F, 1.0F, 100.0F}) {
        controls = {};
        controls.view.keyboard_enabled = true;
        controls.movement = {1, 0};
        controls.flight_vertical = 1;
        controls.debug_flight_speed = multiplier;
        auto const before = character.position();
        character.update(0.01F, world);
        auto const displacement = character.position() - before;
        auto const expected = character.run_speed() * multiplier * 0.01F;
        check(near(displacement.x, expected) && near(displacement.y, expected),
              "debug flight multiplier scales both horizontal travel and ascent at both limits");
    }
    controls = {.flight_vertical = 1};
    character.update(1, world);
    auto const airborne = character.position().y;
    controls = {.toggle_debug_flight = true};
    character.update(0, world);
    check(!character.debug_flying(), "P toggles flight off");
    controls = {};
    character.update(0.1F, world);
    check(character.position().y < airborne,
          "leaving flight resumes gravity with fresh motion state");
}

void prone_toggle()
{
    auto data = make_world_data();
    data.blocks.push_back({{1, 0.6F, -1}, {4, 0.8F, 1}});
    lc1::Continent world{std::move(data)};
    lc1::CharacterInit config{.keyid = 44};
    config.control_style = lc1::ControlStyle::Gestures;
    lc1::Character character{world, {.position = {0, 0, 0}}, config};
    lc1::InputState devices;
    lc1::GameInputRouter input{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    devices.on_key(lc1::Key::Z, true);
    input.update(devices);
    auto controls = lc1::PlayerCharacterController::read_input(input, {.keyboard_enabled = true});
    check(controls.toggle_prone, "Z requests prone toggle");
    check(!lc1::PlayerCharacterController::read_input(input, {}).toggle_prone,
          "keyboard gate blocks prone toggle");
    lc1::PlayerCharacterController controller{controls};
    character.set_controller(&controller);
    character.update(0.35F, world);
    check(near(character.posture().prone(), 0.5F), "prone transition is gradual");
    controls = {};
    character.update(0.35F, world);
    check(near(character.posture().prone(), 1) && near(character.height(), 1.8F * 0.22F),
          "prone persists after the input edge and lowers collision height");
    controls.jump = true;
    controls.gait = lc1::Gait::Sprint;
    character.update(0.1F, world);
    check(character.on_ground() && !character.running(), "prone blocks jumping and sprinting");
    character.move(world, {2, 0, 0});
    controls = {};
    controls.toggle_prone = true;
    character.update(0.01F, world);
    controls = {};
    character.update(1, world);
    check(character.posture().prone() > 0 && character.height() <= 0.6F,
          "prone cannot stand through a low ceiling");
    character.move(world, {-2, 0, 0});
    controls.crouch = true;
    character.update(1, world);
    check(near(character.posture().prone(), 0) && near(character.posture().crouch(), 1),
          "leaving prone returns to the held crouch stance");
}
} // namespace tests
