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
    lc1::scene::GpuModel barrel{
        device,
        lc1::load_configured_model(character, "runtime/client/assets", lc1::CharacterBody{})};
    lc1::scene::GpuModel sword{
        device,
        lc1::load_configured_model(weapon_config, "runtime/client/assets", lc1::CharacterBody{})};
    lc1::MaterialInfo const metal{.parameters = weapon_config.material.value().parameters()};
    lc1::scene::Scene scene;
    auto *player = scene.add_model({.asset = &barrel});
    auto const grip = *barrel.definition().find_node(character.weapon_mount.value());
    auto *weapon = scene.add_model({.asset = &sword, .material = &metal});
    weapon->state.world_transform = player->node_world_matrix(grip);
    scene.add_light(lc1::scene::to_light(
        lc1::scene::DirectionalLight{.base = {.color = {1, 0.95F, 0.9F}, .intensity = 3},
                                     .direction = glm::normalize(glm::vec3{-1, -1, 1})}));
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    lc1::scene::FpsCamera camera;
    camera.set_position({3, 2.5F, -4});
    camera.look_at({0.1F, 1, -0.3F});
    auto render = [&] {
        return capture(device, renderer, frame, camera, scene, {.width = 800, .height = 600});
    };
    player->state.play_animation(*barrel.definition().find_animation(*character.idle_animation),
                                 true);
    auto const rest = render();
    player->state.play_animation(*barrel.definition().find_animation(*character.move_animation),
                                 true);
    player->state.update_animation(0.35F);
    auto const running = render();
    check(rest.output != running.output, "skinned run visibly changes the imported body");
    auto second_frame =
        renderer.make_frame_resources(static_cast<std::uint32_t>(scene.draw_count()));
    auto const other_slot =
        capture(device, renderer, second_frame, camera, scene, {.width = 800, .height = 600});
    check(running.output == other_slot.output, "frame slots render the same skinned pose");
    player->state.play_animation(*barrel.definition().find_animation(*character.idle_animation),
                                 true);
    weapon->state.play_animation(0, false);
    scene.update_animations(0.28F);
    auto const swing = render();
    std::size_t changed = 0;
    for (std::size_t i = 0; i < rest.output.size(); i += 4)
        if (rest.output[i] != swing.output[i] || rest.output[i + 1] != swing.output[i + 1] ||
            rest.output[i + 2] != swing.output[i + 2])
            ++changed;
    check(changed > 100, "imported weapon swing must visibly change rendered coverage");
    save_capture(rest, "artifacts/player-weapon-rest.ppm");
    save_capture(running, "artifacts/player-rumble-run.ppm");
    save_capture(swing, "artifacts/player-weapon-swing.ppm");

    // Exercise production YAML -> world snapshot -> presentation-owned models.
    lc1::GameWorld initial{data, "runtime/server/dialogs/catalog.yaml", "runtime/server"};
    auto snapshot = initial.snapshot();
    // Exercise three independent sword instances and one body-driven axe swing.
    // The shovel and pickaxe use procedural trajectories, not weapon clips.
    for (auto &actor : snapshot.characters) {
        switch (actor.keyid) {
        case 1:
            actor.main_hand = weapon_id;
            break;
        case 2:
            actor.main_hand = 1002;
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
        lc1::WorldPresentation presentation{device,
                                            "runtime/client/assets",
                                            "runtime/client/presentation",
                                            world.continent(),
                                            state,
                                            {},
                                            lc1::PlayerId{73},
                                            world.dialogs().catalog()};
        presentation.update(0, {});
        auto &rumble_state = state.characters.front();
        auto const &rumble_pose = presentation.character_model(rumble_state.keyid).state;
        auto const clip_name = [&]() -> std::string_view {
            check(rumble_pose.playback().has_value(), "Rumble has active animation playback");
            return rumble_pose.definition().animations()[rumble_pose.playback()->animation].name;
        };
        rumble_state.moving = true;
        presentation.update(0.1F, {});
        check(clip_name() == "Run_Base", "movement selects Rumble run clip");
        presentation.update(0.1F, {});
        check(clip_name() == "Run_Base", "rendering the same moving snapshot keeps the run clip");
        rumble_state.moving = false;
        presentation.update(0.1F, {});
        check(clip_name() == "Idle1_Base", "stopping returns Rumble to idle");
        ++rumble_state.attack_sequence;
        rumble_state.attack_progress = 0;
        presentation.update(0.1F, {});
        check(clip_name() == "Rumble_Skin03_Attack1.anm",
              "accepted attack animates the Rumble body");
        rumble_state.attack_progress = 1;
        presentation.update(0, {});
        check(clip_name() == "Idle1_Base", "finished body action returns to idle");
        rumble_state.dead = true;
        rumble_state.reaction_time = 0;
        presentation.update(0.1F, {});
        check(clip_name() == "Death", "death selects authored Rumble animation");
        presentation.update(0.1F, {});
        check(rumble_pose.playback()->time > 0.19, "death playback is not restarted each frame");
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
        auto const expected_eye = glm::vec3{
            (observer_model.node_world_matrix(
                 *observer_model.state.definition().find_node(observer_config.eyes.value())) *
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
            auto const &pose = presentation.weapon_model(bearer->id().value)->state;
            auto const &body = presentation.character_model(bearer->id().value).state;
            auto const timed = bearer->timed_animation();
            auto const animation = timed ? body.definition().find_animation(
                                               bearer->model_config().animation_name(timed->clip))
                                         : std::nullopt;
            auto const recovery = std::max({lc1::combat::cooldown, timed ? timed->duration : 0.F,
                                            weapon->definition().property().attack_duration});
            if (animation) {
                check(body.playback() && body.playback()->animation == *animation,
                      "body plays the configured clip requested by the simulation");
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
        auto const &remote_nod =
            presentation.character_model(world.player(lc1::PlayerId{1}).id().value).state;
        check(remote_nod.playback() && remote_nod.playback()->time > 0.27F,
              "another player's nod sequence starts and advances its character animation");
        std::vector<lc1::scene::Model const *> weapon_models;
        for (auto const *bearer : world.characters()) {
            auto const *weapon = bearer->loadout().main_hand();
            if (!weapon)
                continue;
            auto const *model = presentation.weapon_model(bearer->id().value);
            check(model && !std::ranges::contains(weapon_models, model),
                  "each player's or NPC's equipped weapon has its own scene instance");
            check(bearer->timed_animation() ||
                      (model->state.playback() && model->state.playback()->time > 0.27F),
                  "player and NPC weapon swings advance through character intent");
            weapon_models.push_back(model);
            auto const mount = *presentation.character_model(bearer->id().value)
                                    .asset->definition()
                                    .find_node(bearer->model_config().weapon_mount.value());
            check_weapon_mount(*model, presentation.character_model(bearer->id().value), mount);
        }
        check(weapon_models.size() == 4, "the four equipped actors each display a weapon");
        check(weapon_models[1]->asset == weapon_models[2]->asset,
              "NPC weapons share GPU resources while retaining independent scene instances");
        check(equipped->state.playback()->time > 0.27F, "configured action animation advances");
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
        victim.update(0.3F, world.continent());
        state = lc1::capture_world(world);
        presentation.update(0, {});
        save_capture(capture_victim(), "artifacts/combat-falling.ppm");
        victim.update(0.3F, world.continent());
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
