#include "capture.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/world/environment.hpp"
#include "lc1/platform/input.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iostream>
#include <memory>
#include <ranges>
#include <utility>

namespace tests::pbr {
void shop_signs_test(lc1::Device const &device)
{
    auto world = load_world();
    constexpr lc1::PlayerId observer{1};
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    check(!world.continent().shop_signs().empty(), "the seed map has shop signs to capture");
    for (auto const &[id, sign] : world.continent().shop_signs()) {
        auto people = world.characters();
        auto viewer = std::ranges::find_if(people, [&](auto person) {
            auto d = glm::distance(person->position(), sign.base);
            return d > 5 && d < 16 && !person->dead();
        });
        check(viewer != people.end() && world.transfer_control(observer, (*viewer)->id()),
              "observe the shop from a nearby resident");
        auto state = lc1::capture_world(world);
        auto presentation = make_presentation(
            device, world, state, {.exposure = 2, .encoding = lc1::OutputEncoding::Srgb}, observer);
        settle_world(presentation);
        presentation.update(.2F, {});
        auto frame = renderer.make_frame_resources(presentation.object_capacity());
        lc1::scene::FpsCamera camera;
        camera.set_fov_y(49);
        camera.set_aspect_ratio(1.5F);
        camera.set_zfar(350);
        for (auto language : {lc1::Language::SimplifiedChinese, lc1::Language::English}) {
            float face = language == lc1::Language::English ? -1.F : 1.F;
            // Read from the lane, clear of the crates behind the counter.
            auto const offset =
                face > 0 ? glm::vec3{.65F, 1.62F, 3.25F} : glm::vec3{1.14F, 1.62F, -2.92F};
            check(lc1::WorldCollision{world.continent()}.can_stand(
                      sign.base + glm::vec3{offset.x, 0, offset.z}, .3F, 1.8F),
                  "a customer can stand at the reading position");
            camera.set_position(sign.base + offset);
            camera.look_at(sign.base + glm::vec3{.58F, 1.22F, 0});
            auto text = presentation.world_labels(camera, language);
            auto const &markets = state.players.at(observer).campaign->markets;
            auto const merchant = std::ranges::find_if(markets, [&](auto const &market) {
                return market.sign && market.sign->base == sign.base;
            });
            check(merchant != markets.end(), "the sign belongs to a nearby merchant");
            auto const &messages = presentation.dialogs(language);
            auto const &name = messages.names().character(state.character({merchant->vendor}));
            check(std::ranges::any_of(text,
                                      [&](auto const &line) {
                                          return glm::distance(line.center, sign.base) < 2 &&
                                                 line.normal.z == face && line.text == name;
                                      }),
                  "both sides of the sign bear the merchant's localized name");
            check(merchant->sign->open && !merchant->items.empty(),
                  "the merchant is open for the price list capture");
            for (auto const &item : merchant->items) {
                auto label = messages.item_name(item.id);
                if (item.price.quantity > 1)
                    label = lc1::format_text(messages.names().sign("shop_bundle"), label,
                                             item.price.quantity);
                check(
                    std::ranges::any_of(text,
                                        [&](auto const &line) {
                                            return line.normal.z == face && line.text == label &&
                                                   glm::distance(line.center, sign.base) < 2;
                                        }),
                    "every advertised item and its lot size appear on the face towards the reader");
            }
            auto on_sign = [&](auto const &line) {
                return glm::distance(line.center, sign.base) < lc1::ShopSign::top &&
                       std::abs(line.normal.z) == 1.F;
            };
            auto const &pose = state.player(observer).pose;
            lc1::PlayerView view{world.continent(), pose.position()};
            auto check_catalog = [&] {
                auto labels = presentation.world_labels(view.camera(), language);
                check(
                    std::ranges::equal(text | std::views::filter(on_sign),
                                       labels | std::views::filter(on_sign), {},
                                       &lc1::WorldTextItem::text, &lc1::WorldTextItem::text),
                    "camera mode and zoom preserve every item, stock count and price on the sign");
            };
            check_catalog();
            lc1::InputState pointer;
            pointer.on_scroll({0, 3});
            view.update_pointer(.1F, pointer, {1440, 960}, false);
            view.update_camera(.1F, pose);
            check_catalog();
            view.toggle(pose);
            check_catalog();
            view.toggle(pose);
            check_catalog();
            Capture image;
            for (int i = 0; i < 8; ++i)
                image = capture(device, renderer, frame, camera, presentation.scene(),
                                {.width = 1440, .height = 960}, presentation.output(),
                                vk::Format::eR8G8B8A8Unorm,
                                {.font = &presentation.font(), .world = text, .screen = {}});
            save_capture(image,
                         std::format("artifacts/{}-{}.ppm", id, face > 0 ? "zh-CN" : "en-US"));
        }
        device.wait_idle();
    }
}

void village_test(lc1::Device const &device)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    state.world_hours = 12;
    auto &player = state.characters.front();
    player.pose.world_transform.position = {-5, 0, 103};
    auto const villager = std::ranges::find(state.characters, 12, &lc1::CharacterSnapshot::keyid);
    check(villager != state.characters.end(), "the seed save includes the villager");
    auto const other = std::ranges::find(state.characters, 5, &lc1::CharacterSnapshot::keyid);
    check(other != state.characters.end(), "the seed save includes a second NPC for overrides");
    auto &override_character = *other;
    auto override_config = *villager->model;
    override_config.animation_bindings.value() = {{"Idle", "Idle"}, {"Walk", "Walk"}};
    override_character.timed_animation = lc1::TimedCharacterAnimation{};
    override_config.material.value().base_color_texture =
        std::string{"textures/prototype-white.png"};
    override_character.model = std::make_shared<lc1::ModelConfig const>(std::move(override_config));
    auto presentation = make_presentation(
        device, world, state,
        {.exposure = 2, .bloom_strength = 0.08F, .encoding = lc1::OutputEncoding::Srgb},
        lc1::PlayerId{1});
    auto const *temporary = presentation.character_model(override_character.keyid).asset;
    check(
        temporary &&
            !presentation.character_preview({override_character.keyid}, 0, 1).scene.draws().empty(),
        "a loading actor is present in the world and preview");
    settle_world(presentation);
    check(presentation.character_model(override_character.keyid).asset != temporary,
          "the uploaded material variant replaces its temporary model");
    presentation.update(0.2F, {});
    auto has_fire = [&](lc1::scene::FireKind kind) {
        return std::ranges::contains(presentation.scene().fires(), kind, &lc1::scene::Fire::kind);
    };
    check(has_fire(lc1::scene::FireKind::Furnace), "smithy furnace burns without a held torch");
    check(!has_fire(lc1::scene::FireKind::WallTorch), "wall torches are out in daylight");
    override_character.timed_animation =
        lc1::TimedCharacterAnimation{lc1::CharacterAnimation::SprintStart};
    override_character.moving = true;
    override_character.running = true;
    presentation.update(0.2F, {});
    auto const &sparse_pose = presentation.character_model(override_character.keyid).state;
    auto const sparse_playback = sparse_pose.playback();
    check(sparse_playback && sparse_playback->looping &&
              sparse_pose.definition().animations()[sparse_playback->animation].name == "Walk",
          "a character without a sprint or transition binding falls back to its walk loop");
    auto const &villager_pose = presentation.character_model(villager->keyid).state;
    for (std::size_t index = 0; index < lc1::character_animation_count; ++index) {
        auto const action = static_cast<lc1::CharacterAnimation>(index);
        auto const name = villager->model->animation_name(action);
        if (name.empty())
            continue;
        auto const clip = villager_pose.definition().find_animation(name);
        check(clip.has_value(), "configured villager animation exists in the asset");
        auto const seconds = villager_pose.definition().animations()[*clip].duration() * 0.5F;
        villager->timed_animation = lc1::TimedCharacterAnimation{action, .25F, .5F};
        presentation.update(0.2F, {});
        auto const playback = *villager_pose.playback();
        check(playback.animation == *clip && std::abs(playback.time - seconds) < 0.001F,
              "villager presentation samples the gameplay phase at the model clip duration");
        if (action == lc1::CharacterAnimation::Attack) {
            auto const &body = presentation.character_model(villager->keyid);
            auto const grip =
                *body.state.definition().find_node(villager->model->weapon_mount.value());
            auto const *sword = presentation.weapon_model(villager->keyid);
            check(sword && !sword->state.playback(),
                  "villager Slash drives the sword from the hand animation");
            check_weapon_mount(*sword, body, grip);
        }
    }
    villager->timed_animation = lc1::TimedCharacterAnimation{};
    presentation.update(0, {});
    auto const &embedded_model = *presentation.character_model(villager->keyid).asset;
    auto const &override_model = *presentation.character_model(override_character.keyid).asset;
    check(embedded_model.has_embedded_materials() && override_model.has_embedded_materials(),
          "both villagers retain GLB material bindings");
    auto const draws = presentation.scene().draws();
    lc1::GpuTexture const *first_color = nullptr;
    bool distinct_colors = false;
    bool preserved_normal = false;
    for (std::size_t mesh_index = 0; mesh_index < embedded_model.meshes().size(); ++mesh_index) {
        auto const &embedded = embedded_model.embedded_material(mesh_index);
        auto const &overridden = override_model.embedded_material(mesh_index);
        check(overridden.base_color.texture &&
                  overridden.base_color.texture->image().extent() == vk::Extent2D{1, 1} &&
                  overridden.base_color.texture->color_space() == lc1::TextureColorSpace::Srgb,
              "YAML base color texture overrides the GLB base color slot");
        if (embedded.base_color.texture) {
            distinct_colors |= first_color && first_color != embedded.base_color.texture;
            first_color = embedded.base_color.texture;
        }
        if (embedded.normal.texture) {
            check(overridden.normal.texture && overridden.normal.texture->image().extent() ==
                                                   embedded.normal.texture->image().extent(),
                  "base color override preserves the embedded normal map");
            preserved_normal = true;
        }
        check(std::ranges::any_of(draws,
                                  [&](auto const &draw) {
                                      return draw.mesh == &embedded_model.meshes()[mesh_index] &&
                                             draw.material == &embedded;
                                  }),
              "scene binds each villager mesh to its authored material");
    }
    check(distinct_colors && preserved_normal, "villager uses multiple GLB textures");
    auto const *existing_model = &presentation.character_model(villager->keyid);
    auto entrant = *villager;
    auto bindings = std::make_shared<lc1::ModelConfig>(*entrant.model);
    bindings->eyes_offset.value().translation = std::array{0.0F, 0.2F, 0.0F};
    bindings->animation_bindings.value() = {{"Idle", "Idle"}, {"Walk", "Walk"}};
    entrant.model = std::move(bindings);
    entrant.timed_animation = lc1::TimedCharacterAnimation{};
    ++entrant.keyid;
    while (std::ranges::any_of(state.characters,
                               [&](auto const &entry) { return entry.keyid == entrant.keyid; }))
        ++entrant.keyid;
    auto const entrant_id = entrant.keyid;
    auto const insert_at =
        std::ranges::lower_bound(state.characters, entrant_id, {}, &lc1::CharacterSnapshot::keyid);
    state.characters.insert(insert_at, std::move(entrant));
    auto const initial_capacity = presentation.object_capacity();
    presentation.update(0, {});
    auto const environment = lc1::EnvironmentDefinition::load(
        "runtime/client/presentation/maps.yaml", world.continent());
    check(presentation.scene().lights().size() == environment.lights.size() + 1,
          "ordinary daylight scene contains only the sun and authored environment lights");
    check(presentation.character_model(entrant_id).asset == existing_model->asset,
          "different camera and animation bindings share the same GPU asset");
    check(&presentation.character_model(12) == existing_model &&
              &presentation.character_model(entrant_id) != existing_model &&
              presentation.object_capacity() > initial_capacity,
          "new roster entry creates an instance and preserves existing instances");
    std::erase_if(state.characters, [&](auto const &entry) { return entry.keyid == entrant_id; });
    presentation.update(0, {});
    check(presentation.object_capacity() == initial_capacity,
          "departed NPC releases its draw placements");
    rejects([&] { presentation.character_model(entrant_id); }, "departed NPC instance is gone");
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    auto frame = renderer.make_frame_resources(presentation.object_capacity());
    lc1::scene::FpsCamera camera;
    camera.set_zfar(350);
    camera.set_fov_y(65);
    camera.set_aspect_ratio(1.5F);
    int view = 0;
    for (auto const position :
         {glm::vec3{1, 2.2F, 82}, glm::vec3{24, 32, 86}, glm::vec3{-12, 1.65F, 106},
          glm::vec3{22, 13, 151}, glm::vec3{15, 5, 130}}) {
        camera.set_position(position);
        camera.set_fov_y(view == 2 ? 45 : 65);
        camera.look_at(view == 0   ? glm::vec3{-9, 4, 120}
                       : view == 1 ? glm::vec3{-2, 2, 133}
                       : view == 2 ? glm::vec3{-23, 1.5F, 110}
                       : view == 3 ? glm::vec3{30, 1, 143.5F}
                                   : glm::vec3{16, 1, 121.5F});
        auto const camera_draws = presentation.scene().draws(camera.view_projection_matrix());
        check(camera_draws.size() == presentation.scene().draws().size() &&
                  std::ranges::any_of(
                      camera_draws,
                      [](auto const &draw) { return draw.outside_view && draw.casts_shadow; }),
              "off-camera terrain skips rasterization and retains shadow geometry");
        presentation.update_listener(camera);
        Capture image;
        double gpu_ms = 0;
        for (int warmup = 0; warmup < 20; ++warmup)
            image = capture(device, renderer, frame, camera, presentation.scene(),
                            {.width = 1200, .height = 800}, presentation.output(),
                            vk::Format::eR8G8B8A8Unorm, {}, &gpu_ms);
        save_capture(image, std::format("artifacts/village-{}.ppm", view++));
        std::cout << "Village view GPU ms: " << gpu_ms << '\n';
    }
    state.world_hours = 24;
    presentation.update(0.1F, {});
    check(presentation.scene().lights().size() > environment.lights.size() + 1,
          "wall torches join the moon and permanent lights at midnight");
    check(has_fire(lc1::scene::FireKind::WallTorch) && has_fire(lc1::scene::FireKind::Furnace),
          "night lights the wall torches while the furnace keeps burning");
    camera.set_position({-1, 2, 83});
    camera.look_at({-7, 2, 90});
    camera.set_fov_y(65);
    Capture night;
    for (int i = 0; i < 12; ++i)
        night = capture(device, renderer, frame, camera, presentation.scene(),
                        {.width = 1200, .height = 800}, presentation.output(),
                        vk::Format::eR8G8B8A8Unorm);
    save_capture(night, "artifacts/village-night.ppm");
    state.world_hours = 12;
    presentation.update(.1F, {});
    check(!has_fire(lc1::scene::FireKind::WallTorch) && has_fire(lc1::scene::FireKind::Furnace),
          "daylight extinguishes the wall torches but leaves the forge lit");
    device.wait_idle();
}
} // namespace tests::pbr
