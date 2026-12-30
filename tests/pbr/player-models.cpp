#include "../character-input.hpp"
#include "capture.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/debug/demo-ai-character-controller.hpp"
#include "lc1/scene/gpu-model.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>

namespace tests::pbr {
void player_models_test(lc1::Device const &device)
{
    lc1::Save const data{"runtime/server/saves/01", std::vector<lc1::SerializedPlayer>{{1, 1}}};
    auto const &character = data.characters().at(data.player(lc1::PlayerId{1})).model.value();
    auto const weapon_id = data.characters().at(data.player(lc1::PlayerId{1})).main_hand;
    auto const &weapon_config = data.weapons().at(weapon_id).model.value();
    lc1::scene::GpuModel player_asset{
        device,
        lc1::load_configured_model(character, "runtime/client/assets", lc1::CharacterBody{})};
    lc1::scene::GpuModel sword{
        device,
        lc1::load_configured_model(weapon_config, "runtime/client/assets", lc1::CharacterBody{})};
    lc1::MaterialInfo const metal{.parameters = weapon_config.material.value().parameters()};
    lc1::scene::Scene scene;
    auto *player = scene.add_model({.asset = &player_asset});
    auto const grip = player_asset.definition().find_node(character.weapon_mount.value()).value();
    auto *weapon = scene.add_model({.asset = &sword, .material = &metal});
    scene.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                     .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_position({3, 2.5F, -4});
    camera.look_at({0.1F, 1, -0.3F});
    auto render = [&] {
        weapon->state.world_transform = player->node_world_matrix(grip);
        return capture(device, renderer, frame, camera, scene, {.width = 800, .height = 600});
    };
    using enum lc1::CharacterAnimation;
    auto const clip = [&](lc1::CharacterAnimation action) {
        return player_asset.definition().find_animation(character.animation_name(action)).value();
    };
    player->state.play_animation(clip(Idle), true);
    auto const rest = render();
    player->state.play_animation(clip(Sprint), true);
    player->state.update_animation(0.35F);
    auto const running = render();
    check(rest.output != running.output, "skinned run visibly changes the imported body");
    auto second_frame =
        renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    auto const other_slot =
        capture(device, renderer, second_frame, camera, scene, {.width = 800, .height = 600});
    check(running.output == other_slot.output, "frame slots render the same skinned pose");
    // Keep the body at the same idle pose so only the weapon can change the image.
    player->state.play_animation(clip(Idle), true);
    weapon->state.play_animation(
        sword.definition().find_animation(weapon_config.action_animation.value()).value(), false);
    weapon->state.update_animation(0.28F);
    auto const swing = render();
    std::size_t changed = 0;
    for (std::size_t i = 0; i < rest.output.size(); i += 4)
        if (rest.output[i] != swing.output[i] || rest.output[i + 1] != swing.output[i + 1] ||
            rest.output[i + 2] != swing.output[i + 2])
            ++changed;
    check(changed > 100, "imported weapon swing must visibly change rendered coverage");
    save_capture(rest, "artifacts/player-weapon-rest.ppm");
    save_capture(running, "artifacts/player-run.ppm");
    save_capture(swing, "artifacts/player-weapon-swing.ppm");

    // Exercise production YAML -> world snapshot -> presentation-owned models.
    lc1::GameWorld initial{data, "runtime/server/dialogs/catalog.yaml", "runtime/server"};
    auto snapshot = initial.snapshot();
    // Exercise three independent sword instances and one body-driven axe swing.
    // One swordsman relies solely on the weapon clip.
    constexpr auto weapon_only_actor = 2U;
    for (auto &actor : snapshot.characters) {
        switch (actor.keyid) {
        case 1:
            actor.main_hand = weapon_id;
            break;
        case weapon_only_actor:
            actor.main_hand = 1002;
            // Exercise generic clip playback on the same rig as the blended gait.
            actor.model.value().motion_profile = lc1::MotionProfile::DirectionalClips;
            actor.model.value().animation_bindings.value().erase("Attack");
            actor.model.value().attack_animation.value().clear();
            actor.movement_profile.value().clear();
            break;
        case 3:
            actor.main_hand = 1003;
            break;
        case 12:
            actor.main_hand = 1007;
            break;
        default:
            actor.main_hand = 0;
            break;
        }
    }
    snapshot.session.players.push_back({73, 3});
    auto const equipped_record =
        std::ranges::find(snapshot.weapons, weapon_id, &lc1::SerializedWeapon::keyid);
    check(equipped_record != snapshot.weapons.end(), "the snapshot contains the equipped weapon");
    auto &material = equipped_record->model.value().material.value();
    material.metallic_roughness_texture = material.base_color_texture.value();
    material.emissive_texture = material.base_color_texture.value();
    auto const slot = std::filesystem::path{"artifacts/player-models-save"};
    lc1::Save::write(slot, snapshot);
    lc1::GameWorld world{lc1::Save{slot}, "runtime/server/dialogs/catalog.yaml", "runtime/server"};
    auto state = lc1::capture_world(world);
    {
        auto const walker = std::ranges::find_if(state.characters, [](auto const &actor) {
            return actor.model &&
                   actor.model->motion_profile.value() == lc1::MotionProfile::DirectionalClips;
        });
        check(walker != state.characters.end(),
              "the directional clip binding survives the save round trip");
        walker->pose.world_transform.position = state.player({73}).pose.position();
        walker->pose.world_transform.rotation.y = 0;
        lc1::WorldPresentation presentation{device,
                                            "runtime/client/assets",
                                            "runtime/client/presentation",
                                            world.continent(),
                                            state,
                                            {},
                                            lc1::PlayerId{73},
                                            world.dialogs().catalog()};
        settle_world(presentation);
        // Exercise the seed binding through playback, including the choice of clip and rate.
        auto const &gait = presentation.character_model(walker->keyid).state;
        auto const ankle = gait.definition().find_node("foot_l").value();
        for (bool run : {false, true}) {
            float const speed = run ? 3.5F : 2.1F;
            auto const expected = walker->model->animation_name(run ? Sprint : Walk);
            auto const animation = gait.definition().find_animation(expected).value();
            auto const duration = gait.definition().animations()[animation].duration();
            float const stride = (run ? 2.8F : 1.75F) * duration * walker->proportions.scale;
            for (auto input :
                 {glm::vec2{0, -1}, glm::vec2{-1, -1}, glm::vec2{-1, 0}, glm::vec2{-1, 1},
                  glm::vec2{0, 1}, glm::vec2{1, 1}, glm::vec2{1, 0}, glm::vec2{1, -1}}) {
                auto const direction = glm::normalize(input);
                walker->moving = true;
                walker->running = run;
                walker->horizontal_velocity = speed * direction;
                presentation.update(stride / speed, {});
                auto const cycle = gait.playback().value();
                check(cycle.animation == animation, "the requested gait plays its configured clip");
                auto const &clip = gait.definition().animations()[cycle.animation];
                near(speed * clip.duration() / cycle.rate, stride,
                     "steering preserves the directional rig's distance per cycle");
                // Start-up can join a cycle at either foot. Sample the next left
                // contact and check that the planted foot moves against travel.
                presentation.update((duration - static_cast<float>(cycle.time)) / cycle.rate, {});
                auto const start = gait.model_matrices()[ankle][3];
                presentation.update(stride / speed / 8, {});
                auto const delta = gait.model_matrices()[ankle][3] - start;
                auto const travel = glm::vec2{delta.x, delta.z};
                check(glm::dot(-direction, travel) >
                          glm::length(travel) * std::cos(glm::radians(22.5F)),
                      "the directional rig's supporting foot tracks the requested direction");
                walker->moving = walker->running = false;
                walker->horizontal_velocity = {};
                presentation.update(.25F, {});
            }
        }
        auto &player_state = state.local_player(lc1::PlayerId{1});
        auto const &player_pose = presentation.character_model(player_state.keyid).state;
        auto const playing = [&](lc1::CharacterAnimation action) {
            auto const playback = player_pose.playback();
            return playback && player_pose.definition().animations()[playback->animation].name ==
                                   character.animation_name(action);
        };
        auto const left = player_pose.definition().find_node("foot_l").value();
        auto const right = player_pose.definition().find_node("foot_r").value();
        {
            // Hold the same idle frame and remove the top step under the right foot only.
            auto const terrain = state.terrain;
            auto const pose = player_state.pose;
            auto const base = pose.position() + glm::vec3{0, .5F, 0};
            constexpr float rise = .14F;
            auto const root = base + glm::vec3{0, rise, 0};
            player_state.pose.world_transform.position = root;
            player_state.pose.world_transform.rotation.y = 0;
            lc1::BuildBox const floor{base - glm::vec3{1, .2F, 1}, base + glm::vec3{1, 0, 1}};
            lc1::BuildBox step{base - glm::vec3{1, 0, 1}, root + glm::vec3{1, 0, 1}};
            state.terrain.set_structures({floor, step});
            presentation.update(0, {});
            auto const pelvis = player_pose.definition().find_node("pelvis").value();
            auto const hips = player_pose.node_world_matrix(pelvis)[3].y;
            auto const high = player_pose.node_world_matrix(left)[3];
            auto const low = player_pose.node_world_matrix(right)[3];
            step.max.x = (root.x + low.x) * .5F;
            state.terrain.set_structures({floor, step});
            presentation.update(0, {});
            check(glm::distance(player_pose.node_world_matrix(left)[3], high) < .001F &&
                      glm::distance(player_pose.node_world_matrix(right)[3],
                                    low - glm::vec4{0, rise, 0, 0}) < .001F,
                  "each idle foot follows its own live support surface");
            check(player_pose.node_world_matrix(pelvis)[3].y < hips &&
                      glm::vec3{player_pose.world_transform[3]} == root &&
                      player_state.pose.position() == root,
                  "reaching the lower step lowers the pelvis without moving the character");
            state.terrain = terrain;
            player_state.pose = pose;
            presentation.update(0, {});
        }
        player_state.moving = true;
        player_state.horizontal_velocity = {0, -.6F};
        presentation.update(0.1F, {});
        check(playing(Walk), "movement selects the configured walk clip");
        auto const walk_time = player_pose.playback()->time;
        presentation.update(0.1F, {});
        check(playing(Walk) && player_pose.playback()->time > walk_time,
              "rendering the same moving snapshot advances the walk cycle");
        player_state.moving = false;
        player_state.horizontal_velocity = {};
        presentation.update(0.1F, {});
        check(playing(Idle), "stopping returns the player to idle");

        // Compare the feet in model space so the rider can move with the horse.
        auto const eyes = player_pose.definition().find_node(character.eyes.value()).value();
        // Facing -X, moving along world -Z is a right step even when looking to the side.
        auto const original_pose = player_state.pose;
        player_state.pose.world_transform.rotation.y = 90;
        player_state.pose.relative_look_yaw = -90;
        player_state.moving = true;
        player_state.horizontal_velocity = {0, -1.75F};
        presentation.update(.25F, {});
        auto const walk = player_pose.playback().value();
        float const period =
            player_pose.definition().animations()[walk.animation].duration() / walk.rate;
        auto const step_start = player_pose.model_matrices();
        presentation.update(period / 4, {});
        auto const step = player_pose.model_matrices();
        for (auto foot : {left, right}) {
            auto const delta = step[foot][3] - step_start[foot][3];
            check(std::abs(delta.x) > std::abs(delta.z),
                  "a strafe moves the feet across the body independently of free look");
        }
        player_state.crouch_amount = 1;
        player_state.horizontal_velocity = {-1, -1};
        presentation.update(.3F, {});
        for (bool moving : {false, true}) {
            auto const before = player_pose.model_matrices();
            player_state.moving = moving;
            player_state.horizontal_velocity = moving ? glm::vec2{1, -1} : glm::vec2{};
            presentation.update(0, {});
            auto const after = player_pose.model_matrices();
            for (auto joint : {left, right, eyes, grip})
                for (int axis = 0; axis < 4; ++axis)
                    check(glm::distance(before[joint][axis], after[joint][axis]) < .001F,
                          "starting and stopping preserve the displayed crouch, turn and grip at "
                          "the transition boundary");
            presentation.update(.05F, {});
        }
        player_state.crouch_amount = 0;
        player_state.pose = original_pose;
        player_state.moving = false;
        player_state.horizontal_velocity = {};
        presentation.update(.5F, {});
        auto const standing_pose = player_pose.model_matrices();
        player_state.crouch_amount = 1;
        presentation.update(0, {});
        auto const crouching = player_pose.model_matrices();
        check(crouching[eyes][3].y < standing_pose[eyes][3].y,
              "crouching lowers the eyes of the equipped player");
        for (auto foot : {left, right})
            check(glm::distance(crouching[foot][3], standing_pose[foot][3]) < .001F,
                  "crouching keeps the planted foot in place");
        player_state.crouch_amount = 0;
        auto const foot_stagger = [&] {
            auto const pose = player_pose.model_matrices();
            return pose[left][3].z - pose[right][3].z;
        };
        auto &horse = state.campaign.emplace().horses.emplace_back();
        horse.keyid = 1;
        horse.owner = horse.rider = player_state.keyid;
        horse.place(player_state.pose.position(), player_state.pose.body_yaw());
        presentation.update(.5F, {});
        auto const seated = foot_stagger();
        player_state.running = player_state.moving = true;
        horse.speed = 4.F;
        player_state.horizontal_velocity = {0, -4.F};
        for (int i = 0; i < 6; ++i) {
            state.simulation_seconds += .1;
            presentation.update(.1F, {});
            near(foot_stagger(), seated, "the rider keeps both feet in the stirrups at speed",
                 .02F);
        }
        state.campaign.reset();
        player_state.running = player_state.moving = false;
        player_state.horizontal_velocity = {};

        ++player_state.attack_sequence;
        player_state.attack_progress = 0;
        presentation.update(0.1F, {});
        check(playing(Attack), "accepted attack animates the player body");
        player_state.attack_progress = 1;
        presentation.update(0, {});
        check(playing(Idle), "finished body action returns to idle");
        player_state.dead = true;
        player_state.reaction_time = 0;
        presentation.update(0.1F, {});
        check(playing(Death), "death selects the configured death animation");
        presentation.update(0.1F, {});
        check(playing(Death) && player_pose.playback()->time > 0.19,
              "death playback is not restarted each frame");
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const grass_capacity = presentation.object_capacity();
        presentation.set_grass_density(4);
        auto const sparse_draws = presentation.scene().draws().size();
        presentation.set_grass_density(0);
        auto const bare_draws = presentation.scene().draws().size();
        presentation.set_grass_density(8);
        check(presentation.grass_density() == 8 && bare_draws < sparse_draws &&
                  sparse_draws < presentation.scene().draws().size(),
              "grass density changes visible grass batches");
        check(presentation.object_capacity() == grass_capacity,
              "grass density changes preserve frame resource capacity");
        presentation.set_grass_density(4);
        auto const observed_eye = glm::vec3{presentation.observer_eye_transform()[3]};
        auto const &observer = world.player(lc1::PlayerId{73});
        auto const &observer_model = presentation.character_model(observer.id().value);
        auto const &observer_config = observer.model_config();
        lc1::scene::ModelState rest_pose{observer_model.state.definition()};
        rest_pose.world_transform = observer_model.state.world_transform;
        auto const expected_eye =
            glm::vec3{(rest_pose.node_world_matrix(
                           *rest_pose.definition().find_node(observer_config.eyes.value())) *
                       observer_config.eyes_offset.value().transform().matrix())[3]};
        check(glm::distance(observed_eye, expected_eye) < 0.001F,
              "the observer camera mount belongs to the explicitly bound second player");
        auto const *equipped = presentation.weapon_model(world.player(lc1::PlayerId{1}).id().value);
        check(equipped, "presentation owns YAML-created weapon models");
        auto const &pbr = *equipped->material;
        check(pbr.base_color.texture && pbr.metallic_roughness.texture && pbr.emissive.texture,
              "YAML material loads external textures");
        check(pbr.base_color.texture->color_space() == lc1::TextureColorSpace::Srgb &&
                  pbr.metallic_roughness.texture->color_space() == lc1::TextureColorSpace::Linear,
              "texture cache distinguishes color and data uses of the same image");
        for (auto *bearer : world.characters())
            bearer->set_body_yaw(static_cast<float>(bearer->id().value) * 30);
        lc1::CharacterIntent swing_intent;
        swing_intent.swing_weapon = true;
        for (auto *bearer : world.characters()) {
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            auto const *weapon = bearer->loadout().main_hand();
            if (!weapon)
                continue;
            state = lc1::capture_world(world);
            presentation.update(0, {});
            auto const &held = *presentation.weapon_model(bearer->id().value);
            auto const &pose = held.state;
            auto const recovery = std::max(lc1::combat::cooldown, bearer->melee().duration());
            if (bearer->id().value != weapon_only_actor) {
                auto const &body = presentation.character_model(bearer->id().value);
                auto const &config = bearer->model_config();
                auto const animation =
                    body.state.definition().find_animation(config.animation_name(Attack));
                check(animation && body.state.playback() &&
                          body.state.playback()->animation == *animation,
                      "body plays the configured attack clip");
                if (weapon->definition().action() == lc1::WeaponAction::MeleeAttack) {
                    auto const mount =
                        body.state.definition().find_node(config.weapon_mount.value()).value();
                    auto const start = body.node_world_matrix(mount)[3];
                    apply_character_intent(*bearer, .5F * bearer->melee().duration(),
                                           world.continent(), {});
                    state = lc1::capture_world(world);
                    presentation.update(0, {});
                    check(glm::distance(start, body.node_world_matrix(mount)[3]) > .01F,
                          "the overhead attack moves the sword hand");
                    check_weapon_mount(held, body, mount);
                    check(!pose.playback(), "a grip-driven sword does not swing a second time");
                }
                // Active tool swings override hand rotation until recovery.
                apply_character_intent(*bearer, recovery, world.continent(), {});
                check(bearer->melee().progress() >= 1,
                      "body-driven swing completes before mount check");
                continue;
            }
            check(pose.playback() && pose.playback()->time == 0,
                  std::format("character {} starts weapon {} animation at zero", bearer->id().value,
                              weapon->definition().keyid()));
            presentation.update(0.1F, {});
            check(pose.playback()->time == 0,
                  "rendering the same attack snapshot preserves weapon phase");
            apply_character_intent(*bearer, 0.1F, world.continent(), {});
            state = lc1::capture_world(world);
            presentation.update(0, {});
            auto const clip_duration =
                pose.definition().animations()[pose.playback()->animation].duration();
            auto const phase = bearer->melee().progress();
            check(phase > 0 && phase < 1,
                  "the simulation advances the swing after an empty intent");
            near(pose.playback()->time, phase * clip_duration,
                 "weapon follows the advancing attack phase");
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            state = lc1::capture_world(world);
            presentation.update(0, {});
            near(pose.playback()->time, phase * clip_duration,
                 "continuous swing requests cannot restart an attack during cooldown");
            apply_character_intent(*bearer, recovery, world.continent(), {});
            auto const sequence = bearer->melee().sequence();
            apply_character_intent(*bearer, 0, world.continent(), swing_intent);
            state = lc1::capture_world(world);
            presentation.update(0, {});
            check(bearer->melee().sequence() == sequence + 1 && pose.playback()->time == 0,
                  "after recovery an accepted swing starts its weapon animation at zero");
            lc1::AiContext bindings{
                world.dialogs(),
                [&world](lc1::CharacterId id) -> lc1::Character & { return world.character(id); }};
            lc1::DemoAiCharacterController ai{
                bindings, std::array{bearer},
                std::vector<lc1::Waypoint>{{.position = bearer->position()}}, 0.5F};
            ai.possess(*bearer);
            for (int frame = 0; frame < 10; ++frame) {
                auto const request = ai.decide(0.02F);
                check(request.swing_weapon, "nearby AI keeps requesting swings while stationary");
                apply_character_intent(*bearer, 0.02F, world.continent(), request);
                state = lc1::capture_world(world);
                presentation.update(0.02F, {});
            }
            check(bearer->melee().progress() > phase,
                  "repeated AI requests let the swing progress");
            near(pose.playback()->time, bearer->melee().progress() * clip_duration,
                 "AI weapon follows the advancing attack phase");
            apply_character_intent(*bearer, recovery, world.continent(), {});
        }
        apply_character_intent(world.player(lc1::PlayerId{1}), 0, world.continent(), {.nod = true});
        state = lc1::capture_world(world);
        presentation.update(0.28F, {});
        check(playing(Action) && !player_pose.playback()->looping &&
                  player_pose.playback()->time > 0.27F,
              "another player's nod sequence starts and advances its character animation");
        std::vector<lc1::scene::Model const *> weapon_models;
        for (auto const *bearer : world.characters()) {
            auto const *weapon = bearer->loadout().main_hand();
            if (!weapon)
                continue;
            auto const *model = presentation.weapon_model(bearer->id().value);
            check(model && !std::ranges::contains(weapon_models, model),
                  "each player's or NPC's equipped weapon has its own scene instance");
            if (bearer->id().value == weapon_only_actor)
                check(model->state.playback() && model->state.playback()->time > 0.27F,
                      "the independent weapon swing advances through character intent");
            weapon_models.push_back(model);
            auto const mount = *presentation.character_model(bearer->id().value)
                                    .asset->definition()
                                    .find_node(bearer->model_config().weapon_mount.value());
            check_weapon_mount(*model, presentation.character_model(bearer->id().value), mount);
        }
        check(weapon_models.size() == 4, "the four equipped actors each display a weapon");
        check(weapon_models[1]->asset == weapon_models[2]->asset,
              "NPC weapons share GPU resources while retaining independent scene instances");
        check(!equipped->state.playback(), "the player's sword remains attached after recovery");
        auto configured_frame = renderer.make_frame_resources(presentation.object_capacity());
        for (auto const *bearer : world.characters()) {
            if (bearer == &world.player(lc1::PlayerId{1}))
                continue;
            auto const *weapon = bearer->loadout().main_hand();
            if (!weapon)
                continue;
            lc1::scene::Scene isolated;
            isolated.add_model(presentation.character_model(bearer->id().value));
            isolated.add_light(lc1::scene::to_light(
                lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                             .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
            camera.set_position(bearer->position() + glm::vec3{3, 2.5F, -4});
            camera.look_at(bearer->position() + glm::vec3{0.1F, 1, -0.3F});
            auto const unarmed = capture(device, renderer, configured_frame, camera, isolated,
                                         {.width = 800, .height = 600});
            isolated.add_model(*presentation.weapon_model(bearer->id().value));
            auto const armed = capture(device, renderer, configured_frame, camera, isolated,
                                       {.width = 800, .height = 600});
            std::size_t changed = 0;
            for (std::size_t pixel = 0; pixel < armed.output.size(); pixel += 4)
                if (armed.output[pixel] != unarmed.output[pixel] ||
                    armed.output[pixel + 1] != unarmed.output[pixel + 1] ||
                    armed.output[pixel + 2] != unarmed.output[pixel + 2])
                    ++changed;
            check(changed > 100,
                  std::format("character {} weapon {} changes only {} pixels", bearer->id().value,
                              weapon->definition().keyid(), changed));
            save_capture(armed,
                         std::format("artifacts/character-{}-weapon.ppm", bearer->id().value));
        }
        auto &victim = world.character(lc1::CharacterId{2});
        victim.set_controller(nullptr);
        victim.update(0.7F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        camera.set_position(victim.position() + glm::vec3{3, 2.5F, -4});
        camera.look_at(victim.position() + glm::vec3{0, 0.8F, -0.4F});
        auto capture_victim = [&] {
            lc1::scene::Scene isolated;
            isolated.add_model(presentation.character_model(victim.id().value));
            if (auto const *weapon = presentation.weapon_model(victim.id().value))
                isolated.add_model(*weapon);
            isolated.add_light(lc1::scene::to_light(
                lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                             .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
            return capture(device, renderer, configured_frame, camera, isolated,
                           {.width = 800, .height = 600});
        };
        auto const standing = capture_victim();
        save_capture(standing, "artifacts/combat-standing.ppm");
        victim.take_damage(10);
        victim.update(0.15F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const recoil = capture_victim();
        save_capture(recoil, "artifacts/combat-hit.ppm");
        std::size_t reaction_pixels = 0;
        for (std::size_t pixel = 0; pixel < recoil.output.size(); pixel += 4)
            if (recoil.output[pixel] != standing.output[pixel] ||
                recoil.output[pixel + 1] != standing.output[pixel + 1] ||
                recoil.output[pixel + 2] != standing.output[pixel + 2])
                ++reaction_pixels;
        check(reaction_pixels > 100, "production hit state visibly animates the character");
        victim.take_damage(victim.health().maximum());
        auto const half_fall = victim.timed_animation().value().duration * .5F;
        victim.update(half_fall, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        save_capture(capture_victim(), "artifacts/combat-falling.ppm");
        victim.update(half_fall, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        auto const corpse = capture_victim();
        save_capture(corpse, "artifacts/combat-dead.ppm");
        reaction_pixels = 0;
        for (std::size_t pixel = 0; pixel < corpse.output.size(); pixel += 4)
            if (corpse.output[pixel] != standing.output[pixel] ||
                corpse.output[pixel + 1] != standing.output[pixel + 1] ||
                corpse.output[pixel + 2] != standing.output[pixel + 2])
                ++reaction_pixels;
        check(reaction_pixels > 100, "production death state visibly leaves a fallen character");
        auto const &fallen = presentation.character_model(victim.id().value);
        auto const transform = fallen.state.world_transform;
        auto const &definition = fallen.state.definition();
        auto const death = definition.find_animation(
            victim.model_config().animation_name(lc1::CharacterAnimation::Death));
        if (death) {
            auto const duration = definition.animations()[*death].duration();
            presentation.update(duration + 1, {});
            auto const playback = fallen.state.playback();
            check(playback && playback->animation == *death && !playback->looping &&
                      playback->time == duration,
                  "the death animation ends on its final frame");
        }
        else
            check(!fallen.state.playback(), "procedural death stops idle and nod animations");
        auto const pose = fallen.state.model_matrices();
        presentation.update(1, {});
        check(transform == fallen.state.world_transform && pose == fallen.state.model_matrices(),
              "the fallen character holds its final pose");
        camera.set_position(world.player(lc1::PlayerId{1}).position() + glm::vec3{3, 2.5F, -4});
        camera.look_at(world.player(lc1::PlayerId{1}).position() + glm::vec3{0.1F, 1, -0.3F});
        capture(device, renderer, configured_frame, camera, presentation.scene(),
                {.width = 800, .height = 600});
        device.wait_idle();
    }
    for (auto const name :
         {"factions", "equipments", "weapons", "parties", "characters", "session", "continent"})
        std::filesystem::remove(slot / (std::string{name} + ".yaml"));
    std::filesystem::remove(slot / "terrain.bin");
    std::filesystem::remove(slot);
}
} // namespace tests::pbr
