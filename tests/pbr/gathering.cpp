#include "capture.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <thread>

namespace tests::pbr {
void construction_test(lc1::Device const &device)
{
    using namespace lc1;
    auto world = load_world();
    auto state = capture_world(world);
    state.sites.clear();
    PlayerId const observer{1};
    auto presentation = make_presentation(device, world, state, {}, observer);
    Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    scene::FpsCamera camera;
    camera.set_position({-9, 4.6F, 55});
    camera.set_zfar(350);
    camera.look_at({-12, 1, 48});
    camera.set_aspect_ratio(1.5F);
    auto output = presentation.output();
    output.exposure = 10;
    WorldPresentationInput const view{.map_focus = glm::vec3{-12, 0, 48},
                                      .camera_position = camera.position()};
    auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    while (!presentation.update(0, view)) {
        check(std::chrono::steady_clock::now() < until, "camp terrain streaming settles");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto const id = state.players.at(observer).character_id.value;
    auto &builder = *std::ranges::find(state.characters, id, &CharacterSnapshot::keyid);
    auto const *weapon = presentation.weapon_model(id);
    builder.hammer_phase = .05F;
    presentation.update(0, view);
    auto const *mallet = presentation.weapon_model(id);
    check(mallet && mallet != weapon && mallet->state.visible &&
              (!weapon || !weapon->state.visible),
          "building displays a mallet in place of the equipped weapon");
    auto const raised = mallet->state.world_transform;
    builder.hammer_phase = .5F;
    presentation.update(0, view);
    check(raised != mallet->state.world_transform, "hammer follows the strike");
    builder.hammer_phase.reset();
    presentation.update(0, view);
    check(!mallet->state.visible && presentation.weapon_model(id) == weapon,
          "stopping work restores the previous hand model");
    output.encoding = OutputEncoding::Srgb;
    auto place = [&](BuildKind kind, float x, float z, unsigned turns) {
        auto height = world.continent().ground_height({x, z});
        check(height.has_value(), "camp on dry land");
        state.sites.push_back({static_cast<unsigned>(state.sites.size() + 1),
                               1,
                               kind,
                               x,
                               *height,
                               z,
                               turns,
                               {2, 1},
                               2,
                               1});
    };
    place(BuildKind::Tent, -13.4F, 47, 0);
    place(BuildKind::Chest, -11.45F, 47.55F, 0);
    place(BuildKind::Campfire, -12, 49.3F, 0);
    place(BuildKind::Fence, -9.75F, 48.55F, 1);
    place(BuildKind::Wall, -10.95F, 46, 0);
    std::vector<std::uint8_t> previous;
    for (auto stage : {0, 1, 2}) {
        for (auto &site : state.sites)
            site.work = .5F * stage;
        presentation.update(stage == 2 ? .15F : 0, view);
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        auto image =
            capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output);
        check(previous != image.output, "building stage changes the visible campsite");
        save_capture(image, std::format("artifacts/construction-{}.ppm", stage));
        previous = std::move(image.output);
    }
    state.sites.clear();
    presentation.update(0, view);
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    auto cleared =
        capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output);
    check(previous != cleared.output, "dismantling removes visible camp");
}

void shovel_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    lc1::scene::FpsCamera camera;
    camera.set_position({0, 1.6F, 49.55F});
    camera.look_at({0, -0.12F, 48});
    camera.set_aspect_ratio(1.5F);
    auto output = presentation.output();
    output.exposure = 24;
    output.encoding = lc1::OutputEncoding::Srgb;
    auto overview = camera;
    overview.set_zfar(12800);
    overview.set_position({-4, 5, 46});
    overview.look_at({-1, 0, 38});
    save_capture(
        capture(device, renderer, frame, overview, presentation.scene(), {1080, 720}, output),
        "artifacts/ground-road.ppm");
    overview.set_position({-15, 3, 52});
    overview.look_at({-12, 0, 46});
    save_capture(
        capture(device, renderer, frame, overview, presentation.scene(), {1080, 720}, output),
        "artifacts/ground-meadow.ppm");
    std::vector<std::uint8_t> previous;
    for (int i = 0; i < 3; ++i) {
        if (i) {
            lc1::WorldCollision collision{world.continent(), {}, {}, &state.terrain};
            auto stroke = collision.shovel_stroke({i == 1 ? -0.18F : 0.2F, 1.65F, 49},
                                                  {0, -2, -1.21F}, false);
            check(stroke.has_value() && !state.terrain.edit(world.continent(), *stroke).empty(),
                  "shovel hits terrain");
        }
        presentation.update(0, {});
        auto image =
            capture(device, renderer, frame, camera, presentation.scene(), {900, 600}, output);
        if (i)
            check(image.output != previous, "each scoop changes the rendered surface");
        save_capture(image, std::format("artifacts/shovel-{}.ppm", i));
        previous = std::move(image.output);
    }
}

void tree_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    state.ore_nodes = {
        lc1::OreNode{.keyid = 1, .definition = {}, .instance = {.position = {5, 0, 36}}}};
    auto const player_id = state.players.at(lc1::PlayerId{1}).character_id.value;
    // Eight trees share assets while changing cut stages independently.
    state.trees.clear();
    for (std::uint32_t i = 0; i < 8; ++i)
        state.trees.push_back(
            {.keyid = i + 1,
             .definition = {},
             .instance = {.position = {6.0F + static_cast<float>(i) * 10, 0, 26}}});
    auto definitions = std::make_shared<lc1::WorldDefinitions>(*state.definitions);
    lc1::ModelConfig axe;
    axe.path = "builtin:axe";
    definitions->weapons.insert_or_assign(
        1007, lc1::WeaponDefinition{
                  1007, {.attack = 10, .range = 1.1F}, axe, lc1::WeaponAction::ChopTree});
    auto pickaxe = axe;
    pickaxe.path = "builtin:pickaxe";
    definitions->weapons.insert_or_assign(
        1008, lc1::WeaponDefinition{
                  1008, {.attack = 10, .range = 1.4F}, pickaxe, lc1::WeaponAction::MineOre});
    state.definitions = definitions;
    state.characters.front().main_hand = 1007;
    state.characters.front().pose.world_transform.position = {5, 0, 27};
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    auto villager = std::ranges::find_if(state.characters, [](auto const &actor) {
        return actor.model->path.value() == "models/characters/runtime/villager.glb";
    });
    check(villager != state.characters.end(), "villager fixture has an authored weapon grip");
    auto const grip =
        presentation.character_model(villager->keyid).state.definition().find_node("RightHandGrip");
    check(grip.has_value(), "villager has an authored grip");
    auto const initial_villager = *villager;
    villager->timed_animation.reset();
    for (auto weapon : {1001U, 1007U, 1008U}) {
        villager->main_hand = weapon;
        villager->attack_direction = lc1::AttackDirection::Thrust;
        for (float phase : {-0.5F, 0.0F, 0.5F, 1.0F, 1.5F}) {
            villager->attack_phase = phase;
            auto const time =
                phase < 0 ? lc1::combat::windup * (phase + 1)
                : phase <= 1
                    ? glm::mix(lc1::combat::windup, lc1::combat::active_end, phase)
                    : glm::mix(lc1::combat::active_end, lc1::combat::swing_duration, phase - 1);
            villager->attack_progress = time / lc1::combat::swing_duration;
            ++villager->attack_sequence;
            presentation.update(0, {});
            auto const &body = presentation.character_model(villager->keyid);
            auto const *held = presentation.weapon_model(villager->keyid);
            check(held != nullptr, "thrust weapon is visible");
            check(glm::length(glm::vec3{held->state.world_transform[3] -
                                        body.node_world_matrix(*grip)[3]}) < 0.001F,
                  "thrust weapon stays in the animated grip throughout the attack");
            if (phase >= 0 && phase <= 1)
                check(glm::dot(glm::normalize(glm::vec3{held->state.world_transform[1]}),
                               villager->pose.heading()) > .999F,
                      "thrust weapon points forward during the strike");
        }
    }
    *villager = initial_villager;
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    lc1::scene::FpsCamera camera;
    camera.set_position({9, 8, 36});
    camera.look_at({9, 1, 26});
    camera.set_aspect_ratio(4.0F / 3.0F);
    camera.set_zfar(12800);
    std::vector<std::uint8_t> previous;
    for (auto const stage : {0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U}) {
        state.trees[0].instance.cuts = std::min(stage, 4U);
        state.trees[0].instance.fall_time = stage == 4   ? lc1::Tree::fall_duration * 0.5F
                                            : stage >= 5 ? lc1::Tree::fall_duration
                                                         : 0;
        state.trees[0].instance.pruned = stage >= 6;
        if (stage >= 7)
            state.trees[0].instance.detached.value()[0] = true;
        if (stage >= 8)
            state.trees[0].instance.collected.value()[0] = true;
        if (stage >= 9)
            state.trees[0].instance.detached.value()[1] = true;
        if (stage >= 10)
            state.trees[0].instance.detached.value()[2] = true;
        state.characters.front().attack_progress = 0.4F;
        state.characters.front().attack_direction =
            stage == 8 ? lc1::AttackDirection::Overhead : lc1::AttackDirection::Left;
        state.characters.front().attack_phase = stage == 8 ? .95F : .5F;
        presentation.update(0, {});
        check(presentation.weapon_model(player_id) != nullptr, "axe has a visible held model");
        if (stage == 8) {
            auto const actual = glm::normalize(
                glm::vec3{presentation.weapon_model(player_id)->state.world_transform[1]});
            auto const expected =
                glm::normalize(glm::mat3{state.characters.front().pose.transform().rigid_matrix()} *
                               lc1::combat::blade_endpoint(lc1::AttackDirection::Overhead, .95F));
            check(glm::dot(actual, expected) > .999F,
                  "overhead axe display follows the downward collision sweep");
        }
        auto output = presentation.output();
        output.exposure = 32;
        auto const image = capture(device, renderer, frame, camera, presentation.scene(),
                                   {.width = 800, .height = 600}, output);
        save_capture(image, std::format("artifacts/tree-stage-{}.ppm", stage));
        if (stage >= 4)
            check(image.output != previous,
                  "felling, pruning, segmentation and collection visibly change the tree");
        previous = image.output;
        check(
            frame.material_sampler_configs.size() == 1 && frame.material_sampler_slots.size() == 1,
            "shared material sampler configuration uses one reusable slot across draws and frames");
    }
    villager->main_hand = 1007;
    villager->timed_animation.reset();
    villager->attack_direction = lc1::AttackDirection::Overhead;
    auto const village_position = villager->pose.position();
    camera.set_position(village_position + glm::vec3{2.5F, 2, -3.5F});
    camera.look_at(village_position + glm::vec3{0, 1, 0});
    unsigned capture_index = 0;
    for (float phase : {-0.5F, 0.0F, 0.5F, 1.0F, 1.5F}) {
        villager->attack_phase = phase;
        auto const time =
            phase < 0 ? lc1::combat::windup * (phase + 1)
            : phase <= 1
                ? glm::mix(lc1::combat::windup, lc1::combat::active_end, phase)
                : glm::mix(lc1::combat::active_end, lc1::combat::swing_duration, phase - 1);
        villager->attack_progress = time / lc1::combat::swing_duration;
        ++villager->attack_sequence;
        presentation.update(0, {});
        auto const &body = presentation.character_model(villager->keyid);
        auto const hand = glm::vec3{body.node_world_matrix(*grip)[3]};
        auto const weapon =
            glm::vec3{presentation.weapon_model(villager->keyid)->state.world_transform[3]};
        check(
            glm::length(hand - weapon) < 0.001F,
            "overhead axe stays in the villager grip throughout preparation, strike and recovery");
        auto output = presentation.output();
        output.exposure = 32;
        auto image = capture(device, renderer, frame, camera, presentation.scene(),
                             {.width = 800, .height = 600}, output);
        save_capture(image, std::format("artifacts/villager-overhead-{}.ppm", capture_index++));
    }
    camera.set_position({8, 4, 40});
    camera.look_at({5, 0.8F, 36});
    previous.clear();
    for (unsigned stage = 0; stage < 3; ++stage) {
        auto &ore = state.ore_nodes[0];
        ore.instance.remaining = stage == 1 ? 0 : 3;
        ore.instance.drops[0] = true;
        ore.instance.drop_positions.value()[0] = std::array{5.0F, 0.0F, 36.7F};
        presentation.update(0, {});
        auto output = presentation.output();
        output.exposure = 32;
        auto image = capture(device, renderer, frame, camera, presentation.scene(),
                             {.width = 800, .height = 600}, output);
        save_capture(image, std::format("artifacts/ore-stage-{}.ppm", stage));
        if (stage)
            check(image.output != previous,
                  "depletion and recovery visibly change the local ore model");
        previous = image.output;
    }
    device.wait_idle();
}
} // namespace tests::pbr
