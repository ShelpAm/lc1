#include "../../lc1/character-preview-renderer.hpp"
#include "../../lc1/imgui-layer.hpp"
#include "capture.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/ui/game-ui.hpp"
#include "lc1/game/ui/music-browser.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/text/text-layout.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include "tests.hpp"
#include "world.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <optional>
#include <ranges>
#include <thread>

namespace tests::pbr {
void inventory_preview_test(lc1::Device const &device, lc1::VulkanLoader const &loader,
                            lc1::Instance const &instance, lc1::Window const &window)
{
    auto world = load_world();
    auto state = lc1::capture_world(world);
    auto presentation = make_presentation(device, world, state, {}, lc1::PlayerId{1});
    auto const id = state.players.at(lc1::PlayerId{1}).character_id;
    auto const initial_wearer =
        *std::ranges::find(state.characters, id.value, &lc1::CharacterSnapshot::keyid);
    auto remote = initial_wearer;
    remote.keyid = state.characters.back().keyid + 1;
    remote.model = std::make_shared<lc1::ModelConfig const>();
    remote.base_body = {};
    remote.proportions = {.scale = 2.F};
    remote.pose.body = remote.base_body.scaled(remote.proportions);
    remote.pose.world_transform.position.x += 2000.F;
    state.characters.push_back(remote);
    presentation.update(0, {});
    auto const remote_id = lc1::CharacterId{remote.keyid};
    check(!presentation.character_preview(remote_id, 0, 1).scene.draws().empty(),
          "a distant roster member can be inspected without a world placement");
    state.characters.back().pose.world_transform.position =
        state.player(lc1::PlayerId{1}).pose.position();
    presentation.update(0, {});
    auto const &arrived = presentation.character_model(remote.keyid);
    check(arrived.state.visible, "an arriving character gets a visible world placement");
    auto const eyes = arrived.state.definition().find_node("Eyes").value();
    near(arrived.node_world_matrix(eyes)[3].y - state.characters.back().pose.position().y,
         remote.pose.body.eye_height, "a placeholder's eyes receive the body scale exactly once");
    state.characters.pop_back();
    auto &wearer = *std::ranges::find(state.characters, id.value, &lc1::CharacterSnapshot::keyid);
    wearer.base_body.half_width = .25F;
    wearer.proportions.scale = 1.25F;
    // A mount widens the collision body without widening the rider's helmet.
    wearer.pose.body.half_width = 0.42F;
    presentation.update(0.1F, {.first_person = true});
    auto const drop_position = state.character(id).pose.position() + glm::vec3{0, 0, -1};
    lc1::PlayerView player_view{world.continent(), state.character(id).pose.position()};
    auto preview = presentation.character_preview(id, -20, 1);
    auto &preview_scene = preview.scene;
    check(std::ranges::none_of(preview_scene.draws(),
                               [](auto const &draw) { return draw.view_index_count.has_value(); }),
          "inventory restores the head and helmet hidden in first person");
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1};
    std::array frames{
        renderer.make_frame_resources(static_cast<std::uint32_t>(preview_scene.draw_count())),
        renderer.make_frame_resources(static_cast<std::uint32_t>(preview_scene.draw_count()))};
    lc1::app::CharacterPreviewRenderer portrait_renderer{device, lc1::OutputEncoding::Srgb};
    std::array<lc1::app::CharacterPreviewRenderer::Frame, 2> portrait_frames;
    auto camera = preview.camera;

    // The draw count should only change when the test adds or removes a drop.
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!presentation.update(0, {.first_person = true})) {
        check(std::chrono::steady_clock::now() < deadline, "inventory terrain did not settle");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto const undropped = presentation.scene().draws();
    for (auto const *resource : lc1::game::resources) {
        auto item = presentation.item_preview(resource->keyid, -20, 1);
        auto const meshes = item.scene.draws();
        if (resource == &lc1::game::iron_helmet) {
            check(meshes.front().material->base_color.texture != nullptr &&
                      std::ranges::any_of(
                          preview_scene.draws(),
                          [&](auto const &draw) { return draw.mesh == meshes.front().mesh; }),
                  "the worn and previewed helmet share the GLB's textured geometry");
        }
        auto const fit =
            resource == &lc1::game::iron_helmet ? std::optional{.25F * 1.25F} : std::nullopt;
        lc1::DroppedItem const drop{
            resource->keyid, {drop_position.x, drop_position.y, drop_position.z}, fit};
        state.dropped_items = {drop, drop};
        presentation.update(0, {.first_person = true});
        auto const placed = presentation.scene().draws();
        check(placed.size() == undropped.size() + meshes.size(),
              "co-located units of the same resource contribute one model instance");
        for (auto const &mesh : meshes) {
            auto const on_ground = std::ranges::find_if(placed, [&](auto const &draw) {
                if (draw.mesh != mesh.mesh || draw.view_index_count)
                    return false;
                auto const &bounds = draw.mesh->bounds();
                auto const center =
                    glm::vec3{draw.model_matrix * glm::vec4{(bounds[0] + bounds[1]) * 0.5F, 1}};
                return glm::distance(center, drop_position) < 0.5F;
            });
            check(on_ground != placed.end(),
                  "the drop uses the preview geometry and is visible near the discard position");
            if (resource->category == lc1::game::ResourceCategory::Equipment) {
                auto equipped_matrix = mesh.model_matrix;
                if (fit) {
                    auto const worn = preview_scene.draws();
                    equipped_matrix =
                        std::ranges::find(worn, mesh.mesh, &lc1::DrawItem::mesh)->model_matrix;
                }
                else if (wearer.main_hand == resource->keyid) {
                    auto const *held = presentation.weapon_model(id.value);
                    check(held != nullptr, "the equipped weapon has a visible model");
                    auto const held_meshes = held->state.mesh_placements();
                    auto const held_mesh = std::ranges::find_if(held_meshes, [&](auto const &part) {
                        return &held->asset->meshes()[part.mesh] == mesh.mesh;
                    });
                    check(held_mesh != held_meshes.end(),
                          "equipped and dropped weapons share geometry");
                    equipped_matrix = held_mesh->model_matrix;
                }
                for (int axis = 0; axis < 3; ++axis)
                    near(glm::length(glm::vec3{on_ground->model_matrix[axis]}),
                         glm::length(glm::vec3{equipped_matrix[axis]}),
                         "drop placement preserves the equipped model scale");
            }
        }
        state.dropped_items.clear();
        presentation.update(0, {.first_person = true});
        check(presentation.scene().draws().size() == undropped.size(),
              "collecting the last item removes the world model");
        if (resource == &lc1::game::arrow) {
            auto const tip = wearer.pose.eye_position() + glm::vec3{1, 0, -3};
            glm::vec3 const velocity{3, -2, -10};
            state.arrows.push_back({id, 1, tip, velocity, 7, 20});
            presentation.update(0, {.first_person = true});
            auto const flying = presentation.scene().draws();
            check(flying.size() == undropped.size() + meshes.size(),
                  "a flying arrow adds one visible model");
            auto const shaft = std::ranges::find(flying, meshes.front().mesh, &lc1::DrawItem::mesh);
            check(shaft != flying.end() &&
                      glm::distance(glm::vec3{shaft->model_matrix[3]}, tip) < .001F &&
                      glm::dot(-glm::normalize(glm::vec3{shaft->model_matrix[2]}),
                               glm::normalize(velocity)) > .999F,
                  "the arrow tip and orientation track simulated flight");
            state.arrows.clear();
            presentation.update(0, {.first_person = true});
            check(presentation.scene().draws().size() == undropped.size(),
                  "impact hides the arrow model");
            auto const original = wearer;
            // The authoritative hit can be outside the draw radius while the displayed
            // actor has already moved and turned. Use the same pose for culling and drawing.
            state.dropped_items = {
                {resource->keyid,
                 {drop_position.x + 100, drop_position.y, drop_position.z},
                 {},
                 std::optional{lc1::ArrowImpact{1, id.value, {.2F, .5F, 0}, {0, 0, -1}, 0}}}};
            auto embedded = [&] {
                presentation.update(0, {.first_person = true});
                auto const draws = presentation.scene().draws();
                auto const arrow =
                    std::ranges::find(draws, meshes.front().mesh, &lc1::DrawItem::mesh);
                check(arrow != draws.end(),
                      "the displayed hit is in range even when the received point is distant");
                return arrow->model_matrix;
            };
            wearer.pose.world_transform.rotation.y = 0;
            auto const contact = embedded();
            auto const local_tip = glm::vec3{contact[3]} - wearer.pose.position();
            wearer.pose.world_transform.rotation.y = 90;
            wearer.pose.relative_look_yaw = -45;
            auto const turned = embedded();
            auto const expected =
                wearer.pose.position() + glm::vec3{local_tip.z, local_tip.y, -local_tip.x};
            check(glm::distance(glm::vec3{turned[3]}, expected) < .001F &&
                      glm::normalize(glm::vec3{turned[2]}).x > .999F,
                  "an embedded arrow turns with the displayed body independently of free look");

            // A second arrow strikes the right forearm. Hold the root still while
            // the arm swings through the attack. Both the tip and shaft must follow.
            wearer.pose = original.pose;
            state.dropped_items.clear();
            presentation.update(0, {.first_person = true});
            auto const &body = presentation.character_model(id.value);
            auto const elbow = body.state.definition().find_node("lowerarm_r").value();
            auto const wrist = body.state.definition().find_node("hand_r").value();
            auto const rest = body.node_world_matrix(elbow);
            auto const arm =
                glm::mix(glm::vec3{rest[3]}, glm::vec3{body.node_world_matrix(wrist)[3]}, .4F);
            auto const offset = arm - wearer.pose.position();
            state.dropped_items = {{resource->keyid,
                                    {arm.x, arm.y, arm.z},
                                    {},
                                    std::optional{lc1::ArrowImpact{
                                        2,
                                        id.value,
                                        {offset.x, offset.y / wearer.pose.body.height, offset.z},
                                        {0, 0, -1},
                                        wearer.pose.body_yaw()}}}};
            auto const struck = embedded();
            auto const relative = glm::inverse(rest) * struck;
            ++wearer.attack_sequence;
            wearer.attack_progress = .5F;
            auto const swung = embedded();
            auto const after = glm::inverse(body.node_world_matrix(elbow)) * swung;
            check(glm::distance(swung[3], struck[3]) > .1F &&
                      glm::distance(swung[2], struck[2]) > .1F &&
                      glm::distance(relative[3], after[3]) < .001F &&
                      glm::distance(relative[2], after[2]) < .001F,
                  "the arrow keeps its forearm-local tip and axis while the weapon swings");
            state.dropped_items.clear();
            wearer = original;
            wearer.main_hand = lc1::game::bow.keyid;
            wearer.equipment[lc1::EquipmentType::Shield] = lc1::game::shield.keyid;
            wearer.ranged = true;
            wearer.ammo = resource->keyid;
            wearer.bow_aim = {0, 0, -1};
            auto nock = [&](float power) {
                wearer.bow_draw = power;
                presentation.update(.016F, {.first_person = true});
                auto const draws = presentation.scene().draws();
                auto const arrow =
                    std::ranges::find(draws, meshes.front().mesh, &lc1::DrawItem::mesh);
                check(arrow != draws.end(), "a drawn bow displays the selected arrow");
                return glm::vec3{arrow->model_matrix[3]};
            };
            auto initial = nock(.1F);
            check(glm::distance(initial, wearer.pose.eye_position()) < 1.5F,
                  "the first nocked frame uses the current hand mount");
            auto drawn = nock(1.F);
            check(glm::dot(drawn - initial, wearer.bow_aim) < 0,
                  "drawing the string pulls the nocked arrow back");
            auto const &rig = body.state.definition();
            auto const left = rig.find_node("hand_l").value();
            auto const middle = rig.find_node("middle_01_l").value();
            auto const right = rig.find_node("RightHandGrip").value();
            auto const palm =
                rig.nodes()[middle].transform.translation.y * glm::vec3{.22F, .86F, .075F};
            auto const check_hands = [&](glm::vec3 support, glm::vec3 grip) {
                auto const l = glm::vec3{body.node_world_matrix(left) * glm::vec4{palm, 1}};
                auto const r = glm::vec3{body.node_world_matrix(right)[3]};
                check(glm::distance(l, support) < .005F,
                      "the left palm supports the aimed weapon even with a shield equipped");
                check(glm::distance(r, grip) < .005F,
                      "the right palm meets the arrow nock or crossbow grip");
            };
            // Measure the leather handle between its end caps and the arrow tail
            // 80 cm behind the rendered tip, independently of the IK targets.
            auto const bow = presentation.weapon_model(id.value);
            check(bow, "the drawn bow has a model");
            auto const handle = (glm::vec3{.46875F, -.14F, 0} + glm::vec3{.5F, -.029F, .02F}) * .5F;
            check_hands(glm::vec3{bow->state.world_transform * glm::vec4{handle, 1}},
                        drawn - .8F * wearer.bow_aim);
            auto const shoulder = rig.find_node("upperarm_r").value();
            auto const elbow_offset =
                glm::vec3{body.node_world_matrix(elbow)[3] - body.node_world_matrix(shoulder)[3]};
            check(glm::dot(elbow_offset, wearer.pose.right()) > 0,
                  "the draw elbow stays outside the shoulder at full draw");
            wearer.bow_draw.reset();
            wearer.bow_release = 1;
            presentation.update(.016F, {.first_person = true});
            check(std::ranges::none_of(
                      presentation.scene().draws(),
                      [&](auto const &part) { return part.mesh == meshes.front().mesh; }),
                  "release removes the nocked arrow");
            wearer.main_hand = lc1::game::crossbow.keyid;
            wearer.bow_release = 0;
            nock(1.F);
            auto const crossbow = presentation.weapon_model(id.value);
            check(crossbow, "the loaded crossbow has a model");
            auto const &stock = crossbow->state.world_transform;
            auto const trigger = (glm::vec3{.16F, -.063F, 0} + glm::vec3{.111F, -.158F, 0}) * .5F;
            check_hands(glm::vec3{stock * glm::vec4{.38F, -.05F, 0, 1}},
                        glm::vec3{stock * glm::vec4{trigger, 1}});
            check(body.node_world_matrix(elbow)[3].y < stock[3].y,
                  "the trigger elbow stays below the crossbow stock");
            wearer = original;
            presentation.update(0, {.first_person = true});
        }
        auto item_frame =
            renderer.make_frame_resources(static_cast<std::uint32_t>(item.scene.draw_count()));
        auto const image = capture(device, renderer, item_frame, item.camera, item.scene,
                                   {.width = 128, .height = 192},
                                   {.exposure = 1.2F,
                                    .encoding = lc1::OutputEncoding::Srgb,
                                    .transparent_background = true});
        check(image.output[3] == 0, "item preview background is transparent");
        bool visible = false;
        for (std::size_t pixel = 3; pixel < image.output.size(); pixel += 4)
            visible |= image.output[pixel] == 255;
        check(visible, "every catalog item has visible 3D geometry");
    }

    glfwSetWindowSize(window.handle(), 1280, 900);
    glfwPollEvents();
    lc1::app::ImGuiLayer imgui{window, loader, instance, device, "runtime/client/assets"};
    check(imgui.prepare_swapchain(vk::Format::eR8G8B8A8Unorm, 2, 2),
          "initial backend creation requires texture registration");
    auto texture = imgui.register_texture(*portrait_renderer.image().view());
    lc1::GameUi ui{{}};
    state.players.at(lc1::PlayerId{1}).pruning_progress = .5F;
    presentation.set_volume(0);
    lc1::MusicBrowser music{presentation.audio_context()};
    ui.start_game();
    ui.toggle_player_info();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // Simulate entering the hidden window so GLFW's focused-window fallback does not
    // overwrite the test's mouse positions with the desktop cursor each frame.
    ImGui_ImplGlfw_CursorEnterCallback(window.handle(), GLFW_TRUE);
    io.DisplaySize = {1280, 900};
    io.DeltaTime = 1.0F / 30.0F;
    lc1::scene::Scene backdrop;
    backdrop.set_sky(lc1::scene::Sky{.color = {0.01F, 0.015F, 0.02F}});
    auto draw_ui = [&] {
        ui.update({.world = state,
                   .player_id = lc1::PlayerId{1},
                   .presentation = presentation,
                   .player_view = player_view,
                   .window = window,
                   .music = music,
                   .character_preview_texture = texture});
    };
    auto overlay = [&](lc1::CommandBuffer &commands, lc1::GpuImage const &target) {
        lc1::RenderGraph graph;
        graph.import_resource("output.ui_text");
        imgui.add_pass(graph, {&target.view(), target.extent()});
        check(graph.compile().has_value(), "compile inventory overlay");
        graph.execute(commands);
    };
    auto capture_overlay = [&](int frame) {
        return capture(device, renderer, frames[frame % 2], camera, backdrop,
                       {.width = 1280, .height = 900}, {}, vk::Format::eR8G8B8A8Unorm, {}, nullptr,
                       overlay);
    };
    for (int frame = 0; frame < 24; ++frame) {
        if (frame == 1) {
            io.AddMousePosEvent(180, 740);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        }
        if (frame == 2) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            io.AddMousePosEvent(1000, 850);
        }
        if (frame == 12) {
            ui.set_language(lc1::Language::SimplifiedChinese);
            check(ui.language() == lc1::Language::SimplifiedChinese,
                  "inventory switches to Chinese while open");
            device.wait_idle();
            check(imgui.prepare_swapchain(vk::Format::eR8G8B8A8Unorm, 2, 3),
                  "changed swapchain image count requires texture registration");
            texture = imgui.register_texture(*portrait_renderer.image().view());
        }
        check(!imgui.prepare_swapchain(vk::Format::eR8G8B8A8Unorm, 2, frame < 12 ? 2 : 3),
              "unchanged swapchain preserves texture registrations");
        imgui.begin_frame();
        io.DisplaySize = {1280, 900};
        draw_ui();
        check(ui.character_preview().has_value(),
              "open inventory requests a real character preview");
        auto const request = *ui.character_preview();
        auto current =
            request.resource
                ? presentation.item_preview(*request.resource, request.yaw, request.zoom)
                : presentation.character_preview(request.character, request.yaw, request.zoom);
        lc1::one_time_submit(device, [&](lc1::CommandBuffer &commands) {
            portrait_renderer.record(commands, portrait_frames[frame % 2], current);
        });
        imgui.end_frame();
        auto const image = capture_overlay(frame);
        if (frame == 11 || frame == 23) {
            save_capture(image,
                         frame == 11 ? "artifacts/inventory.ppm" : "artifacts/inventory-zh-CN.ppm");
            auto &player = state.players.at(lc1::PlayerId{1});
            player.pruning_progress.reset();
            player.pickup_resource = lc1::game::wood.keyid;
            auto labels = ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
            auto const &item =
                presentation.dialogs(ui.language()).item_name(*player.pickup_resource);
            check(std::ranges::any_of(labels,
                                      [&](auto const &label) { return label.text.contains(item); }),
                  "pickup uses inventory item names");
            player.pickup_resource.reset();
            auto defenses = std::move(state.defenses);
            auto const &actor = state.player({1});
            auto const feet = actor.pose.position();
            state.defenses = {{.party = actor.party_id,
                               .phase = lc1::DefensePhase::Quiet,
                               .x = feet.x,
                               .z = feet.z},
                              {.party = actor.party_id,
                               .phase = lc1::DefensePhase::Breach,
                               .x = feet.x + 1000,
                               .z = feet.z}};
            auto const &alarm_labels = ui.text().hud;
            auto const alerts = [&] {
                return ui.screen_labels(state, {1}, presentation, {1280, 900});
            };
            auto const quiet = alerts();
            check(std::ranges::none_of(quiet,
                                       [&](auto const &label) {
                                           return label.text.contains(alarm_labels.own_camp);
                                       }),
                  "quiet and distant posts show no alarm");
            auto &nearby = state.defenses.front();
            nearby.phase = lc1::DefensePhase::Investigate;
            nearby.suspect = actor.keyid;
            nearby.warned = true;
            state.defenses.back().x = feet.x + 100;
            check(std::ranges::contains(alerts(), alarm_labels.warned, &lc1::ScreenTextItem::text),
                  "the nearest investigation warns its suspect");
            nearby.phase = lc1::DefensePhase::Retreat;
            nearby.guards = 7;
            nearby.grain = 17;
            nearby.arrows = 13;
            nearby.stone = 5;
            nearby.repaired = 2;
            auto const retreat = alerts();
            check(std::ranges::contains(
                      retreat, lc1::format_text(alarm_labels.defense_stock, 7, 17, 13, 5, 2),
                      &lc1::ScreenTextItem::text) &&
                      std::ranges::any_of(retreat,
                                          [&](auto const &label) {
                                              return label.text.contains(
                                                  alarm_labels.defense_phase.back());
                                          }),
                  "falling back to the keep shows guards and remaining supplies");
            state.defenses = std::move(defenses);
            auto update_dialog = [&](float seconds, bool advance = false) {
                return ui.update_dialog(state, lc1::PlayerId{1}, presentation, seconds, advance);
            };
            auto const locale = frame == 11 ? "en-US" : "zh-CN";
            auto dialog_frame = renderer.make_frame_resources(presentation.object_capacity());
            lc1::scene::FpsCamera observer;
            observer.set_fov_y(49);
            observer.set_zfar(350);
            auto capture_dialog = [&](std::string_view name, auto const &items) {
                auto const dialog =
                    capture(device, renderer, dialog_frame, observer, presentation.scene(),
                            {1280, 900}, {.exposure = 2, .encoding = lc1::OutputEncoding::Srgb},
                            vk::Format::eR8G8B8A8Unorm,
                            {.font = &presentation.font(),
                             .world = presentation.world_labels(observer, ui.language()),
                             .screen = items});
                save_capture(dialog, std::format("artifacts/{}-{}.ppm", name, locale));
            };
            for (auto point :
                 {lc1::ServicePoint::Market, lc1::ServicePoint::Counter, lc1::ServicePoint::Bed}) {
                player.service = lc1::ServiceView{.point = point,
                                                  .stock = 1,
                                                  .price = 3,
                                                  .buyback = 2,
                                                  .coins = 10,
                                                  .grain = 0,
                                                  .open = true,
                                                  .occupied = true,
                                                  .mine = true,
                                                  .sleeping = false,
                                                  .result = lc1::ServiceResult::None};
                if (point == lc1::ServicePoint::Bed) {
                    auto const prompts =
                        ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
                    check(std::ranges::any_of(prompts,
                                              [](auto const &label) {
                                                  return label.text.contains("[1]") &&
                                                         label.text.contains("[2]");
                                              }),
                          "bed exposes both service shortcuts");
                    continue;
                }
                // Market and counter choices now come from the active conversation.
                bool const market = point == lc1::ServicePoint::Market;
                lc1::DialogLine line{};
                line.dialog_id = market ? "rosa" : "lucy";
                auto const &script = world.dialogs().catalog().script(line.dialog_id);
                line.node_id = script.entry;
                auto const &entry =
                    *std::ranges::find(script.nodes, script.entry, &lc1::DialogNode::id);
                auto const npc = std::ranges::find(state.characters, market ? 1201U : 1202U,
                                                   &lc1::CharacterSnapshot::keyid);
                check(npc != state.characters.end(), "service NPC is present");
                auto &speaker = *npc;
                auto const &messages = presentation.dialogs(ui.language());
                auto const interaction = player.interaction_target;
                if (market) {
                    observer.set_position(speaker.pose.eye_position() +
                                          2.6F * speaker.pose.heading());
                    observer.look_at(speaker.pose.position() + glm::vec3{0, 1.18F, 0});
                    player.interaction_target = lc1::CharacterId{speaker.keyid};
                    player.greeting = lc1::Greeting::Merchant;
                    auto const greeting = presentation.world_labels(observer, ui.language());
                    check(std::ranges::contains(greeting,
                                                messages.names().greeting(player.greeting),
                                                &lc1::WorldTextItem::text),
                          "a merchant calls out over the stall before the player engages");
                    auto const prompts = ui.screen_labels(state, {1}, presentation, {1280, 900});
                    check(std::ranges::contains(prompts,
                                                messages.talk(messages.names().character(speaker)),
                                                &lc1::ScreenTextItem::text),
                          "the interaction prompt shows just the talk action and target");
                    capture_dialog("dialog-greeting", prompts);
                    player.greeting = lc1::Greeting::None;
                    player.interaction_target = interaction;
                }
                speaker.dialog_partner = wearer.keyid;
                speaker.speech = line;
                player.dialog = lc1::DialogSnapshot{.speaker = lc1::CharacterId{speaker.keyid},
                                                    .responses = {}};
                for (auto const &choice : entry.choices)
                    player.dialog->responses.push_back(choice.id);
                if (market)
                    player.dialog->responses.push_back("bounty_ask");
                auto const overhead = presentation.world_labels(observer, ui.language());
                check(!std::ranges::contains(overhead, messages.speech(line),
                                             &lc1::WorldTextItem::text),
                      "a local conversation never duplicates the NPC's line above their head");
                auto const saved_scale = io.DisplayFramebufferScale;
                io.DisplayFramebufferScale = {1.875F, 1.875F};
                check(!update_dialog(0), "a new NPC line does not accept a numbered choice");
                auto const partial =
                    ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
                auto const speech = messages.speech(line);
                auto const opening = std::ranges::find(partial, speech, &lc1::ScreenTextItem::text);
                check(opening != partial.end() && opening->visible_codepoints == 1 &&
                          std::ranges::none_of(
                              partial,
                              [](auto const &label) { return label.text.starts_with("1. "); }),
                      "the first letter appears without an answer list");
                check(!update_dialog(0, true) && update_dialog(0),
                      "skip reveals the list before a second press can choose anything");
                auto const prompts =
                    ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
                io.DisplayFramebufferScale = saved_scale;
                auto const spoken = std::ranges::find(prompts, speech, &lc1::ScreenTextItem::text);
                auto const name = std::ranges::find(prompts, messages.names().character(speaker),
                                                    &lc1::ScreenTextItem::text);
                check(spoken != prompts.end() && name != prompts.end() &&
                          name->color.r > name->color.b && name->position.y < spoken->position.y &&
                          spoken->position == opening->position,
                      "the warm speaker name and the line stay in place as choices appear");
                check(entry.choices.size() >= 2, "service offers multiple choices");
                float bottom = 0;
                for (auto const &[index, label] : std::views::enumerate(prompts)) {
                    auto const size =
                        lc1::text::measure_text(presentation.font().atlas(), label.text,
                                                label.line_height, label.max_width);
                    float const x = label.position.x - (label.center_x ? size.width * .5F : 0.F);
                    check(x >= 0 && x + size.width <= 1280 && label.position.y + size.height <= 900,
                          "scaled HUD fits the framebuffer");
                    if (index >= name - prompts.begin()) {
                        check(label.position.y >= bottom - .01F,
                              "wrapped dialog lines do not overlap");
                        bottom = label.position.y + size.height;
                    }
                }
                for (auto const &[i, choice] : std::views::enumerate(entry.choices)) {
                    auto const expected =
                        std::format("{}. {}", i + 1,
                                    presentation.dialogs(ui.language()).response(line, choice.id));
                    check(std::ranges::any_of(
                              prompts, [&](auto const &label) { return label.text == expected; }),
                          "localized service choices follow dialog order");
                }
                if (market) {
                    auto const ask = std::format("{}. {}", player.dialog->responses.size(),
                                                 messages.response(line, "bounty_ask"));
                    check(std::ranges::any_of(prompts,
                                              [&](auto const &label) { return label.text == ask; }),
                          "the merchant appends a numbered bounty inquiry after existing services");
                    player.dialog->speaker = id;
                    player.dialog->responses.clear();
                    auto const previous = wearer.speech;
                    wearer.speech = line;
                    wearer.speech->choice_id = "bounty_ask";
                    check(!update_dialog(0), "the player's own response starts revealing");
                    update_dialog(0, true);
                    auto const answer =
                        ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
                    auto const mine = std::ranges::find(answer, messages.names().character(wearer),
                                                        &lc1::ScreenTextItem::text);
                    check(mine != answer.end() && mine->color.b > mine->color.r &&
                              std::ranges::contains(answer, messages.response(line, "bounty_ask"),
                                                    &lc1::ScreenTextItem::text),
                          "the cool player name appears with the selected response");
                    capture_dialog("dialog-answer", answer);
                    wearer.speech = previous;
                    player.dialog->speaker = lc1::CharacterId{speaker.keyid};
                    using enum lc1::DialogBounty::Status;
                    for (auto status : {Offered, Payable}) {
                        auto const payable = status == Payable;
                        speaker.speech->bounty =
                            lc1::DialogBounty{201, payable ? 0U : 5U, 15, 34, 35, status};
                        player.dialog->responses = {payable ? "bounty_collect" : "bounty_accept",
                                                    "bounty_next", "bounty_previous",
                                                    "bounty_back"};
                        check(!update_dialog(0), "each merchant quote starts a new turn");
                        if (!payable) {
                            update_dialog(.6F);
                            capture_dialog("dialog-speaking",
                                           ui.screen_labels(state, lc1::PlayerId{1}, presentation,
                                                            {1280, 900}));
                        }
                        update_dialog(0, true);
                        auto const quote =
                            ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900});
                        auto const speech = messages.speech(*speaker.speech);
                        auto const choice =
                            messages.response(*speaker.speech, player.dialog->responses.front());
                        check(std::ranges::any_of(
                                  quote,
                                  [&](auto const &label) { return label.text.contains(speech); }) &&
                                  std::ranges::any_of(quote,
                                                      [&](auto const &label) {
                                                          return label.text == "1. " + choice;
                                                      }),
                              "the merchant explains the camp and displays the appropriate reply");
                        capture_dialog(payable ? "bounty-collect" : "bounty", quote);
                    }
                }
                else {
                    auto const dialog =
                        capture(device, renderer, frames[frame % 2], camera, backdrop, {1280, 900},
                                {}, vk::Format::eR8G8B8A8Unorm,
                                {.font = &presentation.font(), .world = {}, .screen = prompts});
                    save_capture(dialog, frame == 11 ? "artifacts/dialog.ppm"
                                                     : "artifacts/dialog-zh-CN.ppm");
                }
                player.dialog.reset();
                speaker.dialog_partner.reset();
                speaker.speech.reset();
                update_dialog(0);
            }
            player.service.reset();
            player.pruning_progress = .5F;
            auto const roster = lc1::format_text(ui.text().hud.party,
                                                 state.party(wearer.party_id).members().size());
            check(std::ranges::any_of(
                      labels, [&](auto const &label) { return label.text.starts_with(roster); }),
                  "HUD follows active inventory language");
            auto const hud =
                capture(device, renderer, frames[frame % 2], camera, backdrop, {1280, 900}, {},
                        vk::Format::eR8G8B8A8Unorm,
                        {.font = &presentation.font(), .world = {}, .screen = std::move(labels)});
            save_capture(hud, frame == 11 ? "artifacts/hud.ppm" : "artifacts/hud-zh-CN.ppm");
        }
    }
    using Page = lc1::GameUi::Page;
    state.players.at(lc1::PlayerId{1}).pruning_progress.reset();
    state.relations.crimes = {{wearer.keyid, state.party(wearer.party_id).faction(), 1, 0, 5}};
    auto draw_page = [&] {
        imgui.begin_frame();
        io.DisplaySize = {1280, 900};
        draw_ui();
        imgui.end_frame();
    };
    auto capture_page = [&](std::string_view file) {
        for (int frame = 0; frame < 2; ++frame) {
            draw_page();
            auto picture = capture_overlay(frame);
            if (frame)
                save_capture(picture, std::format("artifacts/{}-zh-CN.ppm", file));
        }
    };
    ui.toggle_player_info(Page::Guide);
    capture_page("guide");
    ui.toggle_player_info(Page::Relations);
    capture_page("relations");
    if (state.campaign) {
        ui.toggle_player_info(Page::Campaign);
        capture_page("campaign");
        ui.toggle_player_info(Page::Journal);
        auto &journal = state.campaign->journal.value();
        auto const saved = journal;
        journal.clear();
        capture_page("journal-empty");
        using enum lc1::QuestStage;
        if (!state.campaign->camps.empty() && !state.campaign->markets.empty()) {
            auto const camp = state.campaign->camps.front().party;
            auto const vendor = state.campaign->markets.front().vendor;
            journal.push_back({id.value, lc1::QuestKind::Bounty, camp, 15, {{Heard, 9}}, vendor});
            capture_page("journal-leads");
            journal.clear();
            journal.push_back({id.value,
                               lc1::QuestKind::Bounty,
                               camp,
                               15,
                               {{Accepted, 9.25}, {Cleared, 13.4}, {Secured, 14.5}},
                               vendor});
            journal.push_back(
                {id.value, lc1::QuestKind::Delivery, vendor, 7, {{Shortage, 8}, {Delivered, 9}}});
            capture_page("journal");
            check(!ui.character_preview(), "the journal does not request a character preview");
            ui.set_language(lc1::Language::English);
            draw_page();
            save_capture(capture_overlay(0), "artifacts/journal-en-US.ppm");
            ui.set_language(lc1::Language::SimplifiedChinese);
        }
        journal = saved;
    }
    ui.toggle_player_info(Page::Factions);
    capture_page("factions");
    ui.toggle_player_info(Page::Factions);
    capture_page("wanted");

    lc1::GameInputRouter router{lc1::default_game_bindings(), lc1::GameInputContext::Gameplay};
    auto tap = [&](lc1::Key key) {
        lc1::InputState event;
        event.on_key(key, true);
        event.on_key(key, false);
        router.update_game(event, ui.input_modes(), true, false);
        ui.panel_keys(router);
    };
    tap(lc1::Key::M);
    capture_page(ui.map().regional() ? "map-region" : "map-world");
    check(ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900}).empty(),
          "the map hides the gameplay HUD");
    tap(lc1::Key::Tab);
    capture_page(ui.map().regional() ? "map-region" : "map-world");
    if (ui.map().regional())
        tap(lc1::Key::Tab);
    auto click_map = [&](ImVec2 point, ImGuiMouseButton button) {
        io.AddMousePosEvent(point.x, point.y);
        draw_page();
        for (bool down : {true, false}) {
            io.AddMouseButtonEvent(button, down);
            draw_page();
        }
    };
    ImVec2 const center{io.DisplaySize.x * .5F, io.DisplaySize.y * .5F};
    auto const bounds = world.continent().bounds();
    auto const span = bounds.max - bounds.min;
    auto offset = center;
    if (span.x >= span.y)
        offset.x += 120;
    else
        offset.y += 120;
    click_map(offset, ImGuiMouseButton_Right);
    check(ui.map().pins().size() == 1, "a right click places one map pin");
    auto const offset_pin = ui.map().pins().front();
    click_map(center, ImGuiMouseButton_Right);
    auto const pinned = ui.map().pins();
    check(pinned.size() == 2 && pinned[0] != pinned[1] && std::ranges::contains(pinned, offset_pin),
          "a second right click marks a different position without moving the first pin");
    auto const center_pin = pinned[0] == offset_pin ? pinned[1] : pinned[0];
    check(span.x >= span.y ? offset_pin.x > center_pin.x : offset_pin.y > center_pin.y,
          "pin positions follow the map's east and south axes");
    io.AddMousePosEvent(1, 1);
    capture_page("map-pin");
    click_map(center, ImGuiMouseButton_Left);
    check(ui.map().regional() && std::ranges::contains(ui.map().pins(), center_pin),
          "clicking a pin opens its region and keeps the marker");
    capture_page("map-pin-region");
    tap(lc1::Key::Tab);
    tap(lc1::Key::M);
    check(ui.gameplay_enabled(), "closing the map with pins returns to the gameplay HUD");
    auto const original_position = wearer.pose.position();
    auto capture_guidance = [&](glm::vec2 point, std::string_view file) {
        wearer.pose.world_transform.position = {point.x, original_position.y, point.y};
        capture_page(file);
    };
    // Stand between the flags, then step past one so both arrows share the same bearing.
    capture_guidance(glm::mix(center_pin, offset_pin, .3F), "map-guidance");
    capture_guidance(center_pin - glm::normalize(offset_pin - center_pin) * 150.F,
                     "map-guidance-turn");
    capture_guidance(center_pin, "map-guidance-arrival");
    wearer.pose.world_transform.position = original_position;
    {
        auto const saved_view = player_view;
        player_view.set_aspect_ratio(1280.F / 900);
        auto pose = wearer.pose;
        pose.relative_look_pitch = -22;
        player_view.toggle(pose);
        player_view.toggle(pose);
        auto view = player_view.camera();
        presentation.update(0, {.camera_position = view.position()});
        auto view_frame = renderer.make_frame_resources(presentation.object_capacity());
        draw_page();
        auto output = presentation.output();
        output.encoding = lc1::OutputEncoding::Srgb;
        auto picture = capture(
            device, renderer, view_frame, view, presentation.scene(), {1280, 900}, output,
            vk::Format::eR8G8B8A8Unorm,
            {.font = &presentation.font(),
             .world = {},
             .screen = ui.screen_labels(state, lc1::PlayerId{1}, presentation, {1280, 900})},
            nullptr, overlay);
        save_capture(picture, "artifacts/map-guidance-view-zh-CN.ppm");
        player_view = saved_view;
        presentation.update(0, {.first_person = true});
    }
    tap(lc1::Key::M);
    if (ui.map().regional())
        tap(lc1::Key::Tab);
    draw_page();
    check(std::ranges::contains(ui.map().pins(), offset_pin) &&
              std::ranges::contains(ui.map().pins(), center_pin),
          "map pins keep their world positions when the map is reopened");
    click_map(center, ImGuiMouseButton_Right);
    check(ui.map().pins().size() == 1 && ui.map().pins().front() == offset_pin,
          "right-clicking a pin removes only that pin");
    click_map(offset, ImGuiMouseButton_Right);
    check(ui.map().pins().empty(), "right-clicking the last pin clears the map");
    click_map(center, ImGuiMouseButton_Left);
    check(ui.map().regional(), "clicking the world map opens a region");
    io.AddMouseWheelEvent(0, 2);
    capture_page("map-detail");
    tap(lc1::Key::Space);
    auto capture_zoom = [&](float steps, std::string_view file) {
        // Zoom at the player's position on the 1280 x 900 map, then clear the hover tooltip.
        io.AddMousePosEvent(640, 439);
        draw_page();
        io.AddMouseWheelEvent(0, steps);
        draw_page();
        io.AddMousePosEvent(1, 1);
        capture_page(file);
    };
    capture_zoom(2, "map-region-zoom");
    capture_zoom(20, "map-region-close");
    tap(lc1::Key::Space);
    io.AddMousePosEvent(640, 386);
    capture_page("map-hover");
    tap(lc1::Key::Escape);
    check(ui.gameplay_enabled(), "leaving the map restores gameplay");

    auto const original_health = wearer.health;
    wearer.health = 1;
    state.relations.crimes.front().fine = 0;
    state.relations.crimes.front().sentence = 3.5F;
    capture_page("detention");
    wearer.health = original_health;
    state.relations.crimes.clear();
    ui.set_commanding(true);
    lc1::InputState input;
    lc1::PlayerControls orders;
    auto &leader = world.player(lc1::PlayerId{1});
    auto *party = leader.party();
    for (auto *person : world.characters()) {
        if (party->members().size() >= 5)
            break;
        auto &candidate = world.character(person->id());
        if (!candidate.dead() && candidate.ai_controller() &&
            party->can_recruit(leader, candidate) && party->can_afford(leader, candidate))
            party->recruit(leader, candidate);
    }
    world.update(0, {{lc1::PlayerId{1},
                      {.formation_orders = {{.action = lc1::FormationAction::Assign, .number = 1},
                                            {.action = lc1::FormationAction::Shape,
                                             .number = 1,
                                             .shape = lc1::FormationShape::Line}}}}});
    auto troops = lc1::capture_world(world);
    for (int tick = 0; tick < 11; ++tick) {
        input.begin_frame();
        if (tick == 0) {
            input.on_key(lc1::Key::Digit1, true);
            input.on_key(lc1::Key::F3, true);
        }
        if (tick == 1)
            input.on_key(lc1::Key::MouseRight, true);
        if (tick == 3)
            input.on_key(lc1::Key::MouseRight, false);
        if (tick == 4) {
            check(orders.formation_orders.size() == 1, "a right drag sends only one order");
            ui.set_commanding(false);
            input.on_key(lc1::Key::Digit1, false);
            input.on_key(lc1::Key::Digit1, true);
        }
        if (tick == 5)
            input.on_key(lc1::Key::F4, true);
        if (tick == 6)
            input.on_key(lc1::Key::F2, true);
        if (tick == 7)
            input.on_key(lc1::Key::F1, true);
        if (tick == 8) {
            ui.set_commanding(false);
            input.on_key(lc1::Key::Digit1, false);
            input.on_key(lc1::Key::Digit1, true);
            input.on_key(lc1::Key::F6, true);
        }
        if (tick == 9)
            input.on_key(lc1::Key::Tab, true);
        if (tick == 10)
            input.on_key(lc1::Key::F7, true);
        router.update(input, lc1::active_input_contexts(ui.input_modes()).view());
        ui.command_keys(router, troops.party(troops.player(lc1::PlayerId{1}).party_id).formations(),
                        leader.position(), player_view.camera().heading(), orders);
        imgui.begin_frame();
        io.DisplaySize = {1280, 900};
        ui.command_panel(
            {
                .world = troops,
                .player_id = lc1::PlayerId{1},
                .presentation = presentation,
                .player_view = player_view,
                .window = window,
                .music = music,
            },
            world.continent(), router, {tick < 2 ? 680.F : 940.F, 460.F}, orders, true);
        imgui.end_frame();
        auto const picture =
            capture(device, renderer, frames[tick % 2], camera, backdrop,
                    {.width = 1280, .height = 900}, {}, vk::Format::eR8G8B8A8Unorm, {}, nullptr,
                    [&](lc1::CommandBuffer &commands, lc1::GpuImage const &target) {
                        lc1::RenderGraph graph;
                        graph.import_resource("output.ui_text");
                        imgui.add_pass(graph, {&target.view(), target.extent()});
                        check(graph.compile().has_value(), "compile formation overlay");
                        graph.execute(commands);
                    });
        if (tick == 2)
            save_capture(picture, "artifacts/formation-zh-CN.ppm");
        if (tick == 5)
            save_capture(picture, "artifacts/command-zh-CN.ppm");
        if (tick == 7)
            save_capture(picture, "artifacts/orders-zh-CN.ppm");
        if (tick == 8)
            save_capture(picture, "artifacts/layout-compact-zh-CN.ppm");
        if (tick == 9)
            save_capture(picture, "artifacts/layout-panel-zh-CN.ppm");
    }
    check(orders.formation_orders.size() == 3 &&
              orders.formation_orders.back().action == lc1::FormationAction::AdjustLayout &&
              orders.formation_orders.back().adjustment == lc1::LayoutCommand::Automatic &&
              orders.formation_orders.back().number == 1,
          "F6 opens layout and F7 resets it after expanding the panel");
    check(orders.formation_orders[1].action == lc1::FormationAction::Fire &&
              !orders.formation_orders[1].enabled && orders.formation_orders[1].number == 1,
          "keyboard fire orders work without opening the detailed panel");
    check(orders.formation_orders.front().number == 1 &&
              orders.formation_orders.front().order == lc1::FormationOrder::Move &&
              orders.formation_orders.front().columns > 1,
          "a strategic right drag commits one line order for the selected unit");
    auto pose = troops.player(lc1::PlayerId{1}).pose;
    player_view.set_aspect_ratio(1280.F / 900);
    auto scene_frame = renderer.make_frame_resources(
        static_cast<std::uint32_t>(presentation.scene().draw_count()));
    auto &target = *std::ranges::find_if(troops.characters, [&](auto const &c) {
        return !c.dead && c.party_id != party->keyid() && !troops.relations.detained(c.keyid);
    });
    // Keep the two sightlines clear of randomly placed bystanders.
    for (auto &other : troops.characters) {
        if (other.keyid == id.value || other.keyid == target.keyid ||
            glm::distance(other.pose.position(), pose.position()) > 14)
            continue;
        other.pose.world_transform.position.x += 20;
        std::ranges::find(state.characters, other.keyid, &lc1::CharacterSnapshot::keyid)->pose =
            other.pose;
    }
    state.world_hours = 12;
    auto const viewport = window.window_size();
    {
        ui.set_commanding(false);
        lc1::GameInputRouter commands{lc1::default_game_bindings(),
                                      lc1::GameInputContext::Gameplay};
        lc1::PlayerControls request;
        lc1::InputState keys;
        keys.on_key(lc1::Key::G, true);
        auto step = [&](lc1::WorldSnapshot const &snapshot, lc1::Key key, bool down, glm::vec2 at) {
            keys.on_key(key, down);
            commands.update_game(keys, ui.input_modes(), true, false);
            ui.command_keys(commands, snapshot.party(party->keyid()).formations(),
                            leader.position(), player_view.camera().heading(), request);
            imgui.begin_frame();
            io.DisplaySize = {1280, 900};
            ui.command_panel(
                {
                    .world = snapshot,
                    .player_id = lc1::PlayerId{1},
                    .presentation = presentation,
                    .player_view = player_view,
                    .window = window,
                    .music = music,
                },
                world.continent(), commands, viewport * at, request, true);
            imgui.end_frame();
            keys.begin_frame();
        };
        step(state, lc1::Key::MouseRight, true, {.5F, .45F});
        save_capture(capture_overlay(0), "artifacts/command-deployment.ppm");
        step(state, lc1::Key::MouseRight, false, {.5F, .45F});
        request.formation_orders.clear();
        auto selected = troops;
        auto member = party->formations().front().members.front();
        for (auto &c : selected.characters) {
            if (c.party_id != party->keyid() || c.keyid == id.value)
                continue;
            auto pixel = viewport * glm::vec2{c.keyid == member ? .25F : .75F, .5F};
            c.pose.world_transform.position =
                player_view.camera().position() + player_view.screen_ray(pixel, viewport) * 10.F;
        }
        step(selected, lc1::Key::MouseLeft, true, {.2F, .4F});
        step(selected, lc1::Key::MouseLeft, false, {.3F, .6F});
        step(selected, lc1::Key::MouseRight, true, {.4F, .45F});
        step(selected, lc1::Key::MouseRight, false, {.65F, .45F});
        auto const &sent = request.formation_orders;
        check(sent.size() == 1 && sent.front().order == lc1::FormationOrder::Move &&
                  sent.front().members == std::vector{member} && !sent.front().number,
              "box selection and a right drag deploy only the selected soldier");
        auto &enemy =
            *std::ranges::find(selected.characters, target.keyid, &lc1::CharacterSnapshot::keyid);
        glm::vec2 const aim{.72F, .4F};
        enemy.pose.world_transform.position =
            player_view.camera().position() +
            player_view.screen_ray(viewport * aim, viewport) * 10.F -
            glm::vec3{0, enemy.pose.body.height * .5F, 0};
        step(selected, lc1::Key::MouseRight, true, aim);
        step(selected, lc1::Key::MouseRight, false, aim);
        check(sent.size() == 2 && sent.back().target == enemy.keyid &&
                  sent.back().members == std::vector{member},
              "right-click attack keeps the selected soldier without reassigning the group");
    }
    for (bool first : {true, false}) {
        // Aim down the street from above the player in third person.
        pose.relative_look_pitch = first ? 0.F : -25.F;
        player_view.toggle(pose);
        check(!player_view.oblique() && player_view.first_person() == first,
              "command test uses the requested camera");
        for (bool details : {false, true}) {
            ui.set_commanding(false);

            lc1::GameInputRouter commands{lc1::default_game_bindings(),
                                          lc1::GameInputContext::Gameplay};
            lc1::InputState keys;
            lc1::PlayerControls request;
            keys.on_key(details ? lc1::Key::Tab : lc1::Key::G, true);
            keys.on_key(lc1::Key::Digit1, true);
            commands.update_game(keys, ui.input_modes(), true, false);
            ui.command_keys(commands, party->formations(), leader.position(),
                            player_view.camera().heading(), request);
            keys.begin_frame();
            keys.on_key(lc1::Key::MouseRight, true);
            commands.update_game(keys, ui.input_modes(), true, false);
            auto const cursor = viewport * glm::vec2{.8F, .45F};
            auto const aim = details ? cursor : viewport * glm::vec2{.5F, first ? .5F : .35F};
            target.pose.world_transform.position =
                player_view.camera().position() +
                player_view.screen_ray(aim, viewport) * (first ? 5.F : 14.F) -
                glm::vec3{0, target.pose.body.height * .5F, 0};
            if (!details) {
                target.pose.world_transform.position.y = pose.position().y;
                auto &model = *std::ranges::find(state.characters, target.keyid,
                                                 &lc1::CharacterSnapshot::keyid);
                model.pose.world_transform.position = target.pose.position();
                presentation.update(.1F, {.first_person = first});
            }
            auto draw_command = [&](glm::vec2 delta = {}) {
                imgui.begin_frame();
                io.DisplaySize = {1280, 900};
                ui.command_panel(
                    {
                        .world = troops,
                        .player_id = lc1::PlayerId{1},
                        .presentation = presentation,
                        .player_view = player_view,
                        .window = window,
                        .music = music,
                    },
                    world.continent(), commands, cursor, request, true, delta);
                imgui.end_frame();
            };
            draw_command();
            if (!details) {
                auto view = player_view.camera();
                auto output = presentation.output();
                output.encoding = lc1::OutputEncoding::Srgb;
                output.exposure = 2;
                auto image =
                    capture(device, renderer, scene_frame, view, presentation.scene(), {1280, 900},
                            output, vk::Format::eR8G8B8A8Unorm, {}, nullptr, overlay);
                save_capture(image,
                             first ? "artifacts/command-first.ppm" : "artifacts/command-third.ppm");
            }
            check(request.formation_orders.size() == 1 &&
                      request.formation_orders.front().target == target.keyid &&
                      request.formation_orders.front().number == 1 &&
                      request.formation_orders.front().order == lc1::FormationOrder::Charge,
                  "right click attacks the aimed character in first and third person");
            if (!details) {
                auto step = [&](glm::vec2 delta = {}) {
                    commands.update_game(keys, ui.input_modes(), true, false);
                    ui.command_keys(commands, party->formations(), leader.position(),
                                    player_view.camera().heading(), request);
                    draw_command(delta);
                    keys.begin_frame();
                };
                keys.begin_frame();
                keys.on_key(lc1::Key::MouseRight, false);
                keys.on_key(lc1::Key::Digit0, true);
                step();
                auto const member = party->formations().front().members.front();
                auto &ally =
                    *std::ranges::find(troops.characters, member, &lc1::CharacterSnapshot::keyid);
                auto const previous = ally.pose;
                ally.pose.world_transform.position = player_view.camera().position() +
                                                     player_view.screen_ray(aim, viewport) * 3.F -
                                                     glm::vec3{0, ally.pose.body.height * .5F, 0};
                keys.on_key(lc1::Key::MouseLeft, true);
                step();
                keys.on_key(lc1::Key::MouseLeft, false);
                step();
                check(ui.command_group() == 1, "left-clicking a friendly selects its group");
                ally.pose = previous;
                keys.on_key(lc1::Key::MouseRight, true);
                step(viewport * glm::vec2{.18F, .85F} - aim);
                keys.on_key(lc1::Key::MouseRight, false);
                step();
                check(request.formation_orders.size() == 2 &&
                          request.formation_orders.back().order == lc1::FormationOrder::Move &&
                          request.formation_orders.back().number == 1,
                      "quick command cursor moves to the ground and orders the selected group");
                if (!first) {
                    keys.on_key(lc1::Key::G, false);
                    auto const start = std::chrono::steady_clock::now();
                    auto press = [&](bool down, int ms) {
                        keys.on_key(lc1::Key::F1, down);
                        commands.update_game(keys, ui.input_modes(), true, false);
                        ui.command_keys(commands, party->formations(), leader.position(),
                                        player_view.camera().heading(), request,
                                        start + std::chrono::milliseconds(ms));
                        if (ui.command_overlay())
                            draw_command();
                        keys.begin_frame();
                    };
                    press(true, 0);
                    press(false, 50);
                    press(true, 100);
                    press(true, 600);
                    check(request.formation_orders.size() == 2, "preview does not dispatch");
                    press(false, 700);
                    auto hit =
                        player_view.ground_target(viewport * .5F, viewport, leader.position().y);
                    auto const &order = request.formation_orders.back();
                    check(hit && request.formation_orders.size() == 3 && order.number == 1 &&
                              order.order == lc1::FormationOrder::Move &&
                              glm::distance(order.point, glm::vec2{hit->x, hit->z}) < .01F &&
                              !ui.command_overlay(),
                          "release sends the selected group to the aimed ground");
                }
            }
        }
    }
    device.wait_idle();
}
} // namespace tests::pbr
