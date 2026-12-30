#include "capture.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/scene/lights/directional-light.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <memory>
#include <thread>

namespace tests::pbr {
void campfire_test(lc1::Device const &device)
{
    using namespace lc1;
    // A full-screen opaque triangle stands between the camera and the entire fire.
    std::array const vertices{Vertex{.position = {-2, -2, 1.5F}, .normal = {0, 0, 1}, .uv = {0, 0}},
                              Vertex{.position = {4, -2, 1.5F}, .normal = {0, 0, 1}, .uv = {1, 0}},
                              Vertex{.position = {-2, 4, 1.5F}, .normal = {0, 0, 1}, .uv = {0, 1}}};
    std::array<std::uint32_t, 3> const indices{0, 1, 2};
    scene::GpuModel wall{GpuMesh{device, std::span<Vertex const>{vertices},
                                 std::span<std::uint32_t const>{indices}}};
    MaterialInfo material{};
    auto warm = [](glm::vec4 pixel) {
        return pixel.r > 1 && pixel.r > pixel.g && pixel.g > pixel.b;
    };
    for (auto samples : {vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4}) {
        Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, samples};
        std::array frames{renderer.make_frame_resources(1), renderer.make_frame_resources(1)};
        scene::Scene scene;
        scene::FpsCamera camera;
        camera.set_position({0, .5F, 2});
        auto render = [&](int slot) {
            return capture(device, renderer, frames[slot], camera, scene, {161, 121});
        };
        auto const empty = render(0);
        for (int i = 0; i <= 48; ++i) {
            scene.set_fires({{{0, 0, 0}, 0}}, i / 60.);
            render(i % 2);
        }
        auto const burning = render(0);
        check(std::ranges::any_of(burning.hdr, warm), "campfire emits warm HDR light");
        check(render(1).output == burning.output, "paused campfire stays fixed across frame slots");
        scene.set_fires({{{0, 0, 0}, 0}}, 1.);
        check(render(0).output != burning.output, "advancing time changes the fire");
        auto *blocker = scene.add_model({.asset = &wall, .material = &material});
        auto const blocked = render(1);
        scene.set_fires({}, 1.);
        check(render(0).output == blocked.output, "opaque geometry occludes the campfire");
        scene.remove_model(blocker);
        check(render(1).output == empty.output, "removing the campfire clears its contribution");
        for (auto const &fire : std::array{scene::Fire{.position = {},
                                                       .kind = scene::FireKind::WallTorch,
                                                       .scale = {.25F, .5F, .25F}},
                                           scene::Fire{.position = {},
                                                       .kind = scene::FireKind::Furnace,
                                                       .scale = {1.5F, .85F, 1.8F}}}) {
            scene.set_fires({fire}, 1.);
            check(std::ranges::any_of(render(0).hdr, warm), "scaled fire emits warm HDR light");
            scene.set_fires({}, 1.);
            check(render(1).output == empty.output, "removing a scaled fire leaves no afterimage");
        }
        // The sky shader replaces all pixels at clear depth, including those behind a flame.
        renderer.cloud_settings().enabled = true;
        renderer.cloud_settings().density = 0;
        scene.add_light(scene::to_light(scene::DirectionalLight{
            .base = {.color = {1, 1, 1}, .intensity = .45F}, .direction = {0, -1, 0}}));
        scene.set_sky(scene::Sky{.color = {.12F, .19F, .32F}});
        auto const sky = render(0);
        scene.set_fires(
            {{.position = {}, .kind = scene::FireKind::Torch, .scale = {.25F, .5F, .25F}}}, 1.);
        check(frames[0].attachments->hdr_cloud && render(0).output != sky.output,
              "the sky composite preserves the foreground torch");
    }
}

void campfire_benchmark(lc1::Device const &device)
{
    using namespace lc1;
    constexpr auto format = vk::Format::eR8G8B8A8Unorm;
    constexpr OutputSettings output{
        .exposure = 2, .bloom_strength = .12F, .encoding = OutputEncoding::Srgb};
    Renderer renderer{device, {format}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(1);
    scene::Scene scene;
    scene::FpsCamera camera;
    camera.set_zfar(100);
    constexpr vk::Extent2D extent{1920, 1080};
    camera.set_aspect_ratio(float(extent.width) / extent.height);
    // Keep the GPU busy between samples. A full readback here changes GPU clocks.
    GpuImage target{device,
                    format,
                    extent,
                    1,
                    vk::SampleCountFlagBits::e1,
                    vk::ImageUsageFlagBits::eColorAttachment,
                    vk::ImageAspectFlagBits::eColor};
    auto queries =
        device.raii().createQueryPool({.queryType = vk::QueryType::eTimestamp, .queryCount = 2});
    auto const period = device.raii_physical().getProperties().limits.timestampPeriod;
    auto render = [&] {
        one_time_submit(device, [&](CommandBuffer &cmd) {
            auto const &commands = cmd.raii();
            target.transition_layout(commands, vk::ImageLayout::eUndefined,
                                     vk::ImageLayout::eColorAttachmentOptimal,
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite,
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite);
            commands.resetQueryPool(*queries, 0, 2);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, *queries, 0);
            renderer.record(cmd, frame, {&target.view(), extent}, scene, camera, output);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, *queries, 1);
        });
        std::array<std::uint64_t, 2> ticks{};
        check(queries.getResults(0, 2, sizeof(ticks), ticks.data(), sizeof(std::uint64_t),
                                 vk::QueryResultFlagBits::e64) == vk::Result::eSuccess,
              "campfire GPU timestamps available");
        return double(ticks[1] - ticks[0]) * period * 1e-6;
    };
    int tick = 0;
    std::cout
        << "Campfire GPU median ms, 1920x1080 1x, 60 Hz simulation, 20 warmup + 61 measured\n";
    auto measure = [&](char const *label, float distance, std::vector<scene::Fire> const &fires) {
        camera.set_position({0, .5F, distance});
        // Advance and then redraw the same volume at the same camera and time.
        std::array<double, 61> moving{}, frozen{};
        for (int i = -20; i < int(moving.size()); ++i) {
            scene.set_fires(fires, ++tick / 60.);
            for (auto *series : {&moving, &frozen}) {
                auto const ms = render();
                if (i >= 0) {
                    check(ms > 0 && std::isfinite(ms), "valid campfire GPU timestamps");
                    (*series)[i] = ms;
                }
            }
        }
        std::ranges::sort(moving);
        std::ranges::sort(frozen);
        std::cout << label << " moving=" << moving[moving.size() / 2]
                  << " frozen=" << frozen[frozen.size() / 2] << std::endl;
    };
    measure("empty", 6, {});
    measure("offscreen", 6, {{{0, 0, 12}, 0}});
    camera.set_zfar(8000);
    measure("subpixel-furnace", 6000,
            {{.position = {}, .kind = scene::FireKind::Furnace, .scale = {1.56F, .88F, 1.86F}}});
    camera.set_zfar(100);
    camera.set_position({0, .5F, 6});
    for (int i = 0; i < 49; ++i) {
        scene.set_fires({{{0, 0, 0}, 0}}, ++tick / 60.);
        render();
    }
    measure("one-6m", 6, {{{0, 0, 0}, 0}});
    measure("one-2m", 2, {{{0, 0, 0}, 0}});
    measure("four-6m", 6,
            {{{-2.25F, 0, 0}, 0}, {{-.75F, 0, 0}, 1}, {{.75F, 0, 0}, 2}, {{2.25F, 0, 0}, 3}});
    constexpr glm::vec3 torch_scale{.23F, .51F, .23F};
    measure("hand-1.4m", 1.4F,
            {{.position = {0, .3F, 0},
              .kind = scene::FireKind::Torch,
              .scale = torch_scale,
              .trail = {-.08F, .03F}}});
    measure("furnace-3m", 3,
            {{.position = {}, .kind = scene::FireKind::Furnace, .scale = {1.56F, .88F, 1.86F}}});
    std::vector<scene::Fire> torches;
    for (int i = 0; i < 12; ++i)
        torches.push_back({.position = {(.5F + i % 6 - 3) * 1.2F, -.5F + (i / 6) * 1.6F, 0},
                           .kind = scene::FireKind::WallTorch,
                           .scale = torch_scale});
    measure("12-wall-6m", 6, torches);
}

void city_wall_test(lc1::Device const &device)
{
    using namespace lc1;
    auto world = load_world();
    auto state = capture_world(world);
    state.world_hours = 11;
    auto found = std::ranges::find_if(state.sites, [](BuildSite const &site) {
        return site.town.value() && site.intersect({35, 1, 1}, {35, 1, -5});
    });
    check(found != state.sites.end(), "Longwind has a wall east of the gate");
    auto &wall = *found;
    auto presentation = make_presentation(
        device, world, state, {.exposure = 2, .encoding = OutputEncoding::Srgb}, PlayerId{1});
    Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    scene::FpsCamera camera;
    auto const center = wall.position();
    camera.set_zfar(900);
    camera.set_aspect_ratio(1.5F);
    WorldPresentationInput view{};
    auto aim = [&](glm::vec3 eye, glm::vec3 target, float fov) {
        camera.set_position(eye);
        camera.look_at(target);
        camera.set_fov_y(fov);
        view = {.map_focus = target, .camera_position = eye};
    };
    auto shot = [&](std::string_view stage, bool advance = false) {
        auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(90);
        while (!presentation.update(0, view)) {
            check(std::chrono::steady_clock::now() < until, "city terrain streaming settles");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        Capture image;
        for (int i = 0; i < (advance ? 26 : 8); ++i) {
            if (advance) {
                state.simulation_seconds += 1. / 30;
                presentation.update(1.F / 30, view);
            }
            image = capture(device, renderer, frame, camera, presentation.scene(), {1440, 960},
                            presentation.output());
        }
        save_capture(image, std::format("artifacts/city-wall-{}.ppm", stage));
    };
    aim(center + glm::vec3{9, 7, 22}, center + glm::vec3{-2, 4, 0}, 39);
    auto wall_shot = [&](std::string_view stage, bool standing) {
        shot(stage);
        auto const masonry =
            std::ranges::any_of(presentation.scene().draws(), [&](auto const &draw) {
                return glm::distance(glm::vec3{draw.model_matrix[3]}, center) < .01F &&
                       draw.material && draw.material->normal.texture &&
                       draw.model_matrix[1].y == 1.F;
            });
        check(masonry == standing, "only standing walls retain a full-height stone mesh");
    };
    // Keep the same site and camera throughout to exercise cached scene placements.
    wall.damage(20);
    wall_shot("damaged", true);
    wall.damage(80);
    wall_shot("breach", false);
    wall.delivered = wall.cost.quantity();
    wall.work = wall.cost.seconds * .5F;
    wall_shot("rebuilding", false);
    wall.work = wall.cost.seconds;
    wall.durability = 100;
    wall_shot("rebuilt", true);

    auto defense = [&](BuildKind kind) -> BuildSite & {
        auto site = std::ranges::find_if(state.sites, [&](BuildSite const &candidate) {
            return candidate.town.value() == wall.town.value() && candidate.kind == kind;
        });
        check(site != state.sites.end(), "the city has the defense used by this capture");
        return *site;
    };
    auto &gate = defense(BuildKind::Gate);
    aim(gate.position() + glm::vec3{2, 3.8F, 22}, gate.position() + glm::vec3{0, 7.4F, 1}, 55);
    for (bool open : {true, false}) {
        gate.open = open;
        shot(open ? "gate-open" : "gate-closed");
        auto const grille =
            std::ranges::any_of(presentation.scene().draws(), [&](auto const &draw) {
                return glm::distance(glm::vec3{draw.model_matrix[3]}, gate.position()) < .01F &&
                       draw.material && draw.material->normal.texture;
            });
        check(grille != open, "the grille blocks the passage only when the gate is closed");
    }

    aim({-38, 15, 39}, {-26, 3, 7}, 49);
    shot("outworks");
    // Look down the eastern flight, then across the garrison and north courtyard.
    aim({56, 18, -43}, {65, 7, -13}, 48);
    shot("tower-stairs");
    aim({-48, 12, -86}, {-53, 2, -72}, 57);
    shot("barracks");
    aim({-6, 14, -108}, {-20, 6, -128}, 49);
    shot("keep");

    auto &beacon = defense(BuildKind::Beacon);
    state.world_hours = 17.5;
    beacon.lit = true;
    aim(beacon.position() + glm::vec3{8, 5.35F, 9}, beacon.position() + glm::vec3{0, 3, 0}, 45);
    shot("beacon", true);
    check(std::ranges::any_of(presentation.scene().fires(),
                              [&](auto const &fire) {
                                  return glm::distance(glm::vec2{fire.position.x, fire.position.z},
                                                       glm::vec2{beacon.x, beacon.z}) < .01F &&
                                         fire.position.y > beacon.y;
                              }),
          "a lit beacon emits fire above its base");
}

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
    auto settle = [&](WorldPresentationInput const &input) {
        auto const until = std::chrono::steady_clock::now() + std::chrono::seconds(90);
        while (!presentation.update(0, input)) {
            check(std::chrono::steady_clock::now() < until, "camp terrain streaming settles");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    settle(view);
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
    auto const origin = state.sites.back().position();
    builder.pose.world_transform.position = origin + glm::vec3{5, 0, 1};
    place(BuildKind::Fence, -9.75F, 48.55F, 1);
    place(BuildKind::Wall, -10.95F, 46, 0);
    auto campfire_visible = [&] {
        return std::ranges::contains(presentation.scene().fires(), scene::FireKind::Campfire,
                                     &scene::Fire::kind);
    };
    std::vector<std::uint8_t> previous;
    for (auto stage : {0, 1, 2}) {
        for (auto &site : state.sites)
            site.work = .5F * stage;
        float const elapsed = stage == 2 ? .15F : 0;
        state.simulation_seconds += elapsed;
        presentation.update(elapsed, view);
        check(campfire_visible() == (stage == 2), "the campfire lights only on completion");
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        auto image =
            capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output);
        check(previous != image.output, "building stage changes the visible campsite");
        save_capture(image, std::format("artifacts/construction-{}.ppm", stage));
        previous = std::move(image.output);
    }
    state.sites.clear();
    presentation.update(0, view);
    check(!campfire_visible(), "dismantling extinguishes the campfire");
    {
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        auto cleared =
            capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output);
        check(previous != cleared.output, "dismantling removes visible camp");
    }

    place(BuildKind::Campfire, origin.x, origin.z, 1);
    state.world_hours = 24;
    output.exposure = 2;
    camera.set_position(origin + glm::vec3{.53F, .68F, 1.73F});
    camera.look_at(origin + glm::vec3{0, .48F, 0});
    WorldPresentationInput const close{.map_focus = origin, .camera_position = camera.position()};
    settle(close);
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    for (int i = 0; i < 49; ++i) {
        state.simulation_seconds += 1. / 60;
        presentation.update(1.F / 60, close);
        capture(device, renderer, frame, camera, presentation.scene(), {240, 160}, output);
    }
    save_capture(
        capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output),
        "artifacts/campfire-side.ppm");
    camera.set_position(origin + glm::vec3{0, 2, .32F});
    camera.look_at(origin + glm::vec3{0, .3F, 0});
    save_capture(
        capture(device, renderer, frame, camera, presentation.scene(), {1200, 800}, output),
        "artifacts/campfire-above.ppm");
}

void shovel_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    settle_world(presentation);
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
    auto villager = std::ranges::find_if(state.characters, [](auto const &actor) {
        return actor.model->motion_profile.value() == lc1::MotionProfile::Villager;
    });
    check(villager != state.characters.end(), "villager fixture has an authored weapon grip");
    auto renamed = std::make_shared<lc1::ModelConfig>(*villager->model);
    renamed->path.value().insert(0, "./");
    villager->model = renamed;
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    settle_world(presentation);
    auto const grip =
        presentation.character_model(villager->keyid).state.definition().find_node("RightHandGrip");
    check(grip.has_value(), "villager has an authored grip");
    auto const initial_villager = *villager;
    villager->timed_animation.reset();
    villager->moving = false;
    villager->crouch_amount = 0;
    presentation.update(0, {});
    auto const &model = presentation.character_model(villager->keyid);
    auto const eyes = model.state.definition().find_node(renamed->eyes.value()).value();
    auto const standing = model.node_world_matrix(eyes)[3].y;
    villager->crouch_amount = 1;
    presentation.update(0, {});
    check(model.node_world_matrix(eyes)[3].y < standing,
          "the villager profile lowers the head even under a different asset path");
    villager->crouch_amount = 0;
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
