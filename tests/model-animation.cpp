#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/scene/model-instance.hpp"

#include <fstream>
#include <rfl/yaml.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace lc1::scene;

void check(bool condition, char const *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

bool near(glm::vec3 a, glm::vec3 b)
{
    return glm::length(a - b) < 1e-5F;
}

template <typename F> void rejects(F &&action)
{
    try {
        action();
    }
    catch (lc1::Error const &) {
        return;
    }
    throw std::runtime_error("expected animation validation failure");
}

AnimationChannel translation()
{
    return {.times = {0, 2}, .values = std::vector<glm::vec3>{{0, 0, 0}, {4, 0, 0}}};
}

ModelData animated_model(AnimationClip clip)
{
    return {std::vector<Mesh>{},
            {{.transform = {.translation = {7, 0, 0}}},
             {.parent_index = 0, .transform = {.translation = {0, 3, 0}}}},
            {std::move(clip)}};
}

void linear_and_independent_playback()
{
    auto move = translation();
    move.times = {1, 3};
    glm::quat const rest{1, 0, 0, 0};
    auto const turn = glm::angleAxis(glm::radians(90.0F), glm::vec3{0, 0, 1});
    ModelData const model =
        animated_model({.name = "Move",
                        .channels = {move,
                                     {.node = 1,
                                      .path = AnimationChannel::Path::Rotation,
                                      .times = {0, 2},
                                      .values = std::vector<glm::quat>{rest, turn}},
                                     {.node = 1,
                                      .path = AnimationChannel::Path::Scale,
                                      .times = {0, 2},
                                      .values = std::vector<glm::vec3>{{1, 1, 1}, {3, 3, 3}}}}});
    ModelInstance first{model.definition()};
    ModelInstance second{model.definition()};
    first.play_animation(0, false);
    second.play_animation(0);
    first.update_animation(1);
    check(near(first.local_transforms()[0].translation, {0, 0, 0}),
          "hold the first key before its time");
    check(near(first.local_transforms()[1].scale, {2, 2, 2}), "linearly interpolate scale");
    float const diagonal = std::sqrt(0.5F);
    check(near(first.local_transforms()[1].rotation * glm::vec3{1, 0, 0}, {diagonal, diagonal, 0}),
          "spherical quaternion interpolation");
    check(near(first.local_transforms()[1].translation, {0, 3, 0}),
          "unanimated properties retain the default pose");
    check(second.playback()->time == 0 && near(second.local_transforms()[1].scale, {1, 1, 1}),
          "shared clips have independent playback state and poses");
    first.update_animation(1);
    check(near(first.local_transforms()[0].translation, {2, 0, 0}),
          "interpolate keys with a nonzero start time");
    check(near(glm::vec3{first.model_matrices()[1][3]}, {2, 3, 0}),
          "animated parents move child nodes");
    first.update_animation(100);
    check(first.playback()->time == 3 && near(first.local_transforms()[0].translation, {4, 0, 0}),
          "nonlooping playback holds the final pose");
    second.update_animation(6.5F);
    check(second.playback()->time == 0.5, "loop across multiple periods");
    second.update_animation(std::numeric_limits<float>::max());
    check(std::isfinite(second.playback()->time) && second.playback()->time < 3,
          "large finite deltas wrap without overflow");
    first.reset_pose();
    check(!first.playback() && near(first.local_transforms()[0].translation, {7, 0, 0}),
          "reset stops playback and restores the shared default pose");
    first.update_animation(1);
    check(near(first.local_transforms()[0].translation, {7, 0, 0}),
          "stopped instances keep their pose");
}

void steps_and_rotations()
{
    auto channel = translation();
    channel.interpolation = AnimationChannel::Interpolation::Step;
    channel.times = {0, 1, 2};
    channel.values = std::vector<glm::vec3>{{0, 0, 0}, {2, 0, 0}, {4, 0, 0}};
    ModelData const model = animated_model({.channels = {channel}});
    ModelInstance instance{model.definition()};
    instance.play_animation(0);
    instance.update_animation(0.5F);
    check(near(instance.local_transforms()[0].translation, {0, 0, 0}),
          "step interpolation holds the left key");
    instance.update_animation(0.5F);
    check(near(instance.local_transforms()[0].translation, {2, 0, 0}),
          "step switches exactly on a key");
    instance.update_animation(1);
    check(instance.playback()->time == 0 &&
              near(instance.local_transforms()[0].translation, {0, 0, 0}),
          "loop boundary samples the first key");

    glm::quat const rotation = glm::angleAxis(0.7F, glm::vec3{0, 1, 0});
    ModelData const antipodal = animated_model(
        {.channels = {{.path = AnimationChannel::Path::Rotation,
                       .times = {0, 1},
                       .values = std::vector<glm::quat>{rotation * 2.0F, -rotation * 3.0F}}}});
    ModelInstance turn{antipodal.definition()};
    turn.play_animation(0);
    turn.update_animation(0.5F);
    check(near(turn.local_transforms()[0].rotation * glm::vec3{0, 0, -1},
               rotation * glm::vec3{0, 0, -1}),
          "equivalent antipodal quaternions follow the shortest path");
    check(std::abs(glm::length(turn.local_transforms()[0].rotation) - 1) < 1e-5F,
          "sampled quaternions are normalized");

    ModelData const single =
        animated_model({.channels = {{.times = {0}, .values = std::vector<glm::vec3>{{1, 2, 3}}}}});
    ModelInstance hold{single.definition()};
    hold.play_animation(0);
    hold.update_animation(100);
    check(hold.playback()->time == 0 && near(hold.local_transforms()[0].translation, {1, 2, 3}),
          "zero-duration clips hold a single key");
}

void invalid_data_and_atomic_updates()
{
    auto invalid = [](AnimationChannel channel) {
        rejects([&] { animated_model({.channels = {channel}}); });
    };
    auto channel = translation();
    channel.node = 2;
    invalid(channel);
    channel = translation();
    channel.times = {};
    invalid(channel);
    channel = translation();
    channel.times = {0, 0};
    invalid(channel);
    channel = translation();
    channel.times = {-1, 2};
    invalid(channel);
    channel = translation();
    channel.times = {0, std::numeric_limits<float>::infinity()};
    invalid(channel);
    channel = translation();
    channel.values = std::vector<glm::vec3>{{1, 2, 3}};
    invalid(channel);
    channel = translation();
    channel.values =
        std::vector<glm::vec3>{{0, 0, 0}, {std::numeric_limits<float>::quiet_NaN(), 0, 0}};
    invalid(channel);
    channel = translation();
    channel.path = AnimationChannel::Path::Rotation;
    invalid(channel);
    channel = translation();
    channel.path = static_cast<AnimationChannel::Path>(99);
    invalid(channel);
    channel = translation();
    channel.interpolation = static_cast<AnimationChannel::Interpolation>(99);
    invalid(channel);
    channel = translation();
    channel.path = AnimationChannel::Path::Scale;
    channel.values = std::vector<glm::vec3>{{1, 1, 1}, {0, 1, 1}};
    invalid(channel);
    channel = translation();
    channel.path = AnimationChannel::Path::Rotation;
    channel.values = std::vector<glm::quat>{{1, 0, 0, 0}, {0, 0, 0, 0}};
    invalid(channel);
    rejects([] { animated_model({.channels = {}}); });
    channel = translation();
    rejects([&] { animated_model({.channels = {channel, channel}}); });

    ModelData const model = animated_model({.channels = {translation()}});
    ModelInstance instance{model.definition()};
    instance.play_animation(0);
    instance.update_animation(0.5F);
    rejects([&] { instance.play_animation(1); });
    rejects([&] { instance.update_animation(-1); });
    rejects([&] { instance.update_animation(std::numeric_limits<float>::quiet_NaN()); });
    check(instance.playback()->time == 0.5 &&
              near(instance.local_transforms()[0].translation, {1, 0, 0}),
          "invalid commands preserve playback and pose");
    channel = translation();
    channel.path = AnimationChannel::Path::Scale;
    channel.times = {0, 1};
    channel.values = std::vector<glm::vec3>{{1, 1, 1}, {-1, 1, 1}};
    ModelData const crossing = animated_model({.channels = {channel}});
    ModelInstance scale{crossing.definition()};
    scale.play_animation(0);
    rejects([&] { scale.update_animation(0.5F); });
    check(scale.playback()->time == 0 && near(scale.local_transforms()[0].scale, {1, 1, 1}),
          "an interpolated singular scale cannot partially commit the pose or time");
}

void definition_outlives_geometry()
{
    auto const definition = [] {
        auto model = lc1::make_character_model(lc1::CharacterBody{});
        return std::move(model).definition();
    }();
    ModelInstance first{definition};
    ModelInstance second{definition};
    first.play_animation(0);
    first.update_animation(1);
    check(first.mesh_instances(glm::mat4{1}).size() == 2,
          "runtime definition expands meshes after the CPU model has been destroyed");
    check(!near(first.local_transforms()[1].rotation * glm::vec3{0, 0, -1},
                second.local_transforms()[1].rotation * glm::vec3{0, 0, -1}),
          "animation remains independent after CPU geometry is released");
    first.reset_pose();
    check(near(first.local_transforms()[1].rotation * glm::vec3{0, 0, -1},
               second.local_transforms()[1].rotation * glm::vec3{0, 0, -1}),
          "reset uses the retained default pose after CPU geometry is released");
}

void mesh_expansion_and_character_content()
{
    ModelData const model{
        std::vector<Mesh>{Mesh{{}, {}}, Mesh{{}, {}}},
        {{.transform = {.translation = {1, 0, 0}}},
         {.parent_index = 0, .transform = {.translation = {0, 2, 0}}, .mesh_index = 1},
         {.parent_index = 0, .transform = {.translation = {0, 0, 3}}, .mesh_index = 1}},
        {{.channels = {translation()}}}};
    ModelInstance instance{model.definition()};
    instance.play_animation(0);
    instance.update_animation(1);
    auto const meshes = instance.mesh_instances(glm::translate(glm::mat4{1}, glm::vec3{10, 0, 0}));
    check(model.definition().draw_count() == 2 && meshes.size() == 2 && meshes[0].mesh == 1 &&
              meshes[1].mesh == 1,
          "mesh-less nodes are skipped and repeated mesh references produce separate draws");
    check(near(glm::vec3{meshes[0].model_matrix[3]}, {12, 2, 0}) &&
              near(glm::vec3{meshes[1].model_matrix[3]}, {12, 0, 3}),
          "animated hierarchy and external world transform are applied exactly once");
    rejects([&] { instance.mesh_instances(glm::mat4{0}); });
    instance.set_local_transform(
        0, {.rotation = glm::angleAxis(glm::radians(90.0F), glm::vec3{0, 0, 1}),
            .scale = {0.0316F, 2, 1}});
    instance.set_local_transform(
        1, {.translation = {1, 0, 0},
            .rotation = glm::angleAxis(glm::radians(90.0F), glm::vec3{1, 0, 0})});
    auto const grip = instance.node_rotation(1);
    check(near(glm::vec3{instance.node_world_matrix(1, glm::mat4{1})[3]}, {0, 0.0316F, 0}) &&
              near(grip * glm::vec3{0, 1, 0}, {0, 0, 1}) &&
              near(grip * glm::vec3{0, 0, 1}, {1, 0, 0}),
          "scaled ancestors move the hand while its orientation follows the authored rotations");

    lc1::CharacterBody const body{.half_width = 0.4F, .height = 2.1F};
    auto const character = lc1::make_character_model(body);
    ModelInstance character_instance{character.definition()};
    check(character.mesh_count() == 2 && character.definition().draw_count() == 2 &&
              character.definition().animations().size() == 2,
          "character placeholder has independently drawable body and head plus shared idle "
          "animation");
    float bottom = std::numeric_limits<float>::max();
    float top = std::numeric_limits<float>::lowest();
    for (auto const &mesh : character_instance.mesh_instances(glm::mat4{1}))
        for (auto const &vertex : character.vertices(mesh.mesh)) {
            auto const point = mesh.model_matrix * glm::vec4{vertex.position, 1};
            bottom = std::min(bottom, point.y);
            top = std::max(top, point.y);
        }
    check(std::abs(bottom) < 1e-5F && std::abs(top - body.height) < 1e-5F,
          "articulated default pose retains the collision body's dimensions and foot origin");
    character_instance.play_animation(0);
    character_instance.update_animation(1);
    check(
        !near(character_instance.local_transforms()[1].rotation * glm::vec3{0, 0, -1}, {0, 0, -1}),
        "the shared idle clip changes the head pose");
}

void flashlight_content()
{
    lc1::ModelConfig config;
    config.path = "builtin:flashlight";
    auto const model = lc1::load_configured_model(config, "/nonexistent", lc1::CharacterBody{});
    check(model.mesh_count() == 1 && !model.vertices().empty(),
          "flashlight geometry needs no external asset");
    for (auto const &vertex : model.vertices())
        check(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) &&
                  std::isfinite(vertex.position.z) &&
                  std::abs(glm::length(vertex.normal) - 1.0F) < 0.001F,
              "flashlight vertices have finite positions and unit normals");
    auto const vertices = model.vertices();
    auto const indices = model.indices();
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        auto const &a = vertices[indices[i]];
        auto const &b = vertices[indices[i + 1]];
        auto const &c = vertices[indices[i + 2]];
        check(glm::dot(glm::cross(b.position - a.position, c.position - a.position),
                       a.normal + b.normal + c.normal) > 0,
              "flashlight triangles face outward");
    }
}

void player_nod_clip()
{
    auto const model = lc1::make_character_model(lc1::CharacterBody{});
    auto const clips = model.definition().animations();
    auto const clip = std::ranges::find(clips, "Nod", &AnimationClip::name);
    check(clip != clips.end() && clip->duration() == 3, "player nod clip lasts three seconds");
    ModelInstance player{model.definition()};
    ModelInstance npc{model.definition()};
    check(!player.playback(), "player starts without automatic animation playback");
    player.play_animation(static_cast<std::size_t>(clip - clips.begin()), false);
    npc.play_animation(0);
    player.update_animation(0.3F);
    auto const forward = player.local_transforms()[1].rotation * glm::vec3{0, 0, -1};
    check(forward.y < -0.4F, "player head pitches down at the first nod key");
    check(near(player.local_transforms()[0].translation, {0, 0, 0}) &&
              near(player.local_transforms()[0].scale, {1, 1, 1}),
          "nodding leaves the body transform unchanged");
    check(near(npc.local_transforms()[1].rotation * glm::vec3{0, 0, -1}, {0, 0, -1}),
          "player nodding does not change the NPC's pose");
    player.update_animation(0.3F);
    check(near(player.local_transforms()[1].rotation * glm::vec3{0, 0, -1}, {0, 0, -1}),
          "the head returns upright between nods");
    player.update_animation(0.3F);
    check((player.local_transforms()[1].rotation * glm::vec3{0, 0, -1}).y < -0.4F,
          "the clip contains a second nod");
    player.update_animation(2.1F);
    check(near(player.local_transforms()[1].rotation * glm::vec3{0, 0, -1}, {0, 0, -1}),
          "the single nod sequence returns to its resting pose");
    player.update_animation(0.3F);
    check(near(player.local_transforms()[1].rotation * glm::vec3{0, 0, -1}, {0, 0, -1}),
          "completed nodding does not repeat");
}

void imported_player_and_weapon()
{
    auto const root = std::filesystem::path{__FILE__}.parent_path() / "fixtures";
    auto const read = [&](char const *name) {
        std::ifstream stream{root / name};
        auto result = rfl::yaml::read<lc1::ModelConfig, rfl::NoOptionals>(stream);
        if (!result)
            throw std::runtime_error(result.error().what());
        lc1::validate_model_config(*result);
        return *result;
    };
    auto config = read("character-model.yaml");
    lc1::CharacterBody const body{};
    auto const barrel = lc1::load_configured_model(config, root, body);
    ModelInstance player{barrel.definition()};
    glm::vec3 minimum{std::numeric_limits<float>::max()};
    glm::vec3 maximum{std::numeric_limits<float>::lowest()};
    for (auto const &draw : player.mesh_instances(glm::mat4{1}))
        for (auto const &vertex : barrel.vertices(draw.mesh)) {
            auto const point = glm::vec3{draw.model_matrix * glm::vec4{vertex.position, 1}};
            minimum = glm::min(minimum, point);
            maximum = glm::max(maximum, point);
        }
    check(near(minimum, {-body.half_width, 0, -body.half_width}) &&
              near(maximum, {body.half_width, body.height, body.half_width}),
          "imported barrel is centred, grounded and fitted to the player's collision body");
    auto const eyes = barrel.definition().find_node("Eyes");
    check(eyes && near(glm::vec3{player.node_world_matrix(*eyes, glm::mat4{1})[3]},
                       {0, body.eye_height, 0}),
          "import normalization does not scale the eye mount");

    auto const weapon = lc1::load_configured_model(read("weapon-model.yaml"), root, body);
    ModelInstance instance{weapon.definition()};
    auto const grip = *weapon.definition().find_node("Grip");
    auto const mesh = *weapon.definition().find_node("KingdomLongsword");
    auto const rest = instance.node_world_matrix(mesh, glm::mat4{1});
    auto const grip_position = instance.node_world_matrix(grip, glm::mat4{1})[3];
    instance.play_animation(0, false);
    instance.update_animation(0.28F);
    auto const moving = instance.node_world_matrix(mesh, glm::mat4{1});
    check(!near(glm::vec3{rest[1]}, glm::vec3{moving[1]}) &&
              near(glm::vec3{instance.node_world_matrix(grip, glm::mat4{1})[3]},
                   glm::vec3{grip_position}),
          "weapon swings around its fixed grip");
    auto const mount = *barrel.definition().find_node("RightHandGrip");
    auto const world = player.node_world_matrix(
        mount, glm::translate(glm::mat4{1}, glm::vec3{5, 2, -3}) *
                   glm::rotate(glm::mat4{1}, glm::radians(90.0F), glm::vec3{0, 1, 0}));
    auto const followed = instance.node_world_matrix(mesh, world);
    check(near(glm::vec3{followed[3]}, glm::vec3{world * moving[3]}),
          "weapon pose follows the player's translation and yaw");
    instance.update_animation(1);
    instance.update_animation(1);
    check(near(glm::vec3{instance.node_world_matrix(mesh, glm::mat4{1})[1]}, glm::vec3{rest[1]}),
          "single swing finishes in the resting pose without looping");
    instance.play_animation(0, false);
    check(instance.playback()->time == 0, "another click restarts the swing");

    auto textured_config = read("weapon-model.yaml");
    textured_config.path = std::string{"textured-prop.obj"};
    textured_config.material.value().normal_texture = std::string{"normal.png"};
    auto const textured = lc1::load_configured_model(textured_config, root, body);
    check(std::ranges::all_of(
              textured.vertices(),
              [](auto const &vertex) { return glm::length(glm::vec3{vertex.tangent}) > 0.9F; }),
          "configured normal texture generates tangents before GPU upload");

    config.transform.value().scale = std::array<float, 3>{1, 0, 1};
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.eyes_offset.value().translation =
        std::array<float, 3>{0, std::numeric_limits<float>::quiet_NaN(), 0};
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.eyes_offset.value().scale = std::array<float, 3>{1, 0, 1};
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.nodes.value()[1].parent_index = std::optional<std::size_t>{1};
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.material.value().roughness = -1.0F;
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.animations.value()[0].channels[0].times[1] = -1;
    rejects([&] { lc1::validate_model_config(config); });
    config = read("character-model.yaml");
    config.path = std::string{"../outside.obj"};
    rejects([&] { lc1::validate_model_config(config); });
}

void first_person_visibility_mask()
{
    lc1::ModelConfig config;
    std::vector<ModelNode> nodes{{.name = "Body"},
                                 {.name = "Head", .parent_index = 0},
                                 {.name = "Hair", .parent_index = 1},
                                 {.name = "Hand", .parent_index = 0}};
    auto const mask = lc1::first_person_hidden_nodes(config, nodes);
    check(!mask[0] && mask[1] && mask[2] && !mask[3],
          "head visibility includes descendants but retains torso and hands");
    config.first_person_hidden_nodes = std::vector<std::string>{};
    auto const all_visible = lc1::first_person_hidden_nodes(config, nodes);
    check(std::ranges::none_of(all_visible, [](bool hidden) { return hidden; }),
          "empty first-person mask retains all nodes");
}

} // namespace

int main()
{
    try {
        linear_and_independent_playback();
        steps_and_rotations();
        invalid_data_and_atomic_updates();
        mesh_expansion_and_character_content();
        definition_outlives_geometry();
        flashlight_content();
        player_nod_clip();
        imported_player_and_weapon();
        first_person_visibility_mask();
        std::cout << "Model animation tests passed\n";
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
