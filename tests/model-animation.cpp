#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/world/character-presentation.hpp"
#include "lc1/scene/model-state.hpp"
#include "support/check.hpp"
#include "support/fixtures.hpp"

#include <fstream>
#include <rfl/yaml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace tests {
using namespace lc1::scene;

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

ModelDefinition::Source animated_model(AnimationClip clip)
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
    ModelDefinition::Source const model =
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
    ModelState first{model.definition()};
    ModelState second{model.definition()};
    first.play_animation(0, false);
    second.play_animation(0, true);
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
    ModelState seek{model.definition()};
    seek.set_local_transform(1, {.translation = {42, 0, 0}});
    seek.play_animation(0, false, 2);
    check(seek.playback()->time == first.playback()->time && !seek.playback()->looping &&
              seek.model_matrices() == first.model_matrices(),
          "a timed start samples from the default pose exactly as one advance would");
    seek.play_animation(0, true, 6.5F);
    check(seek.playback()->time == 0.5, "a timed looping start wraps multiple periods");
    seek.play_animation(0, false, 100);
    check(seek.playback()->time == 3, "a timed one-shot start clamps to the last frame");
    first.update_animation(100);
    check(first.playback()->time == 3 && near(first.local_transforms()[0].translation, {4, 0, 0}),
          "nonlooping playback holds the final pose");
    second.update_animation(6.5F);
    check(second.playback()->time == 0.5, "loop across multiple periods");
    second.set_playback_rate(2);
    second.update_animation(0.5F);
    second.set_playback_rate(0.5F);
    second.update_animation(1);
    check(second.playback()->time == 2, "rate changes preserve playback phase");
    second.play_animation(0, true);
    second.update_animation(1);
    check(second.playback()->time == 1, "new clips start at normal speed");
    second.update_animation(std::numeric_limits<float>::max());
    check(std::isfinite(second.playback()->time) && second.playback()->time < 3,
          "large finite deltas wrap without overflow");
    auto stride = translation();
    stride.times = {0, 1};
    stride.values = std::vector<glm::vec3>{{0, 0, 0}, {8, 0, 0}};
    ModelDefinition const legs{
        0,
        {ModelNode{}},
        {{.name = "Walk", .channels = {translation()}}, {.name = "Run", .channels = {stride}}}};
    ModelState gait{legs};
    gait.play_animation(0, true);
    gait.update_animation(.5F);
    gait.blend_animation(1, .5F);
    check(near(gait.local_transforms()[0].translation, {1.5F, 0, 0}) &&
              gait.playback()->time == .5 && gait.playback()->animation == 0,
          "different stride durations blend at the same phase without resetting playback");
    gait.update_animation(.5F);
    gait.blend_animation(1, 1);
    check(near(gait.local_transforms()[0].translation, {4, 0, 0}),
          "increasing the running weight lengthens the stride at mid-cycle");
    first.reset_pose();
    check(!first.playback() && near(first.local_transforms()[0].translation, {7, 0, 0}),
          "reset stops playback and restores the shared default pose");
    first.update_animation(1);
    check(near(first.local_transforms()[0].translation, {7, 0, 0}),
          "stopped instances keep their pose");
}

void alternate_motion()
{
    auto secondary = translation();
    secondary.node = 1;
    ModelDefinition const model{0,
                                {ModelNode{}, {.parent_index = 0}},
                                {{.name = "Walk", .channels = {translation()}},
                                 {.name = "AlternateMotion", .channels = {secondary}}}};
    lc1::CharacterSnapshot actor{};
    actor.moving = true;
    lc1::AlternateMotion motion{model};
    ModelState pose{model};
    pose.play_animation(0, true, .25F);
    auto const offset = [&] { return pose.local_transforms()[1].translation.x; };
    motion.update(pose, actor, 1);
    check(offset() == 0, "the default layer ignores movement");
    pose.use_alternate_layer = true;
    motion.update(pose, actor, 1, true);
    check(offset() == 0, "mounted travel does not count as walking");
    motion.update(pose, actor, 1);
    check(offset() == 2 && pose.playback()->animation == 0 && pose.playback()->time == .25 &&
              near(pose.local_transforms()[0].translation, {.5F, 0, 0}),
          "motion samples its own channels and clock without replacing the gait");

    ModelState other{model};
    other.use_alternate_layer = true;
    lc1::AlternateMotion other_motion{model};
    other_motion.update(other, actor, .25F);
    check(other.local_transforms()[1].translation.x == .5F && offset() == 2,
          "characters sharing a model respond independently");
    ModelDefinition const original{
        0, {ModelNode{}}, {{.name = "Walk", .channels = {translation()}}}};
    ModelState unmodified{original};
    unmodified.use_alternate_layer = true;
    lc1::AlternateMotion{original}.update(unmodified, actor, 1);
    check(!unmodified.playback() && near(unmodified.local_transforms()[0].translation, {}),
          "models without the optional clip keep their pose");

    actor.moving = false;
    motion.update(pose, actor, 1);
    check(offset() > 0 && offset() < 2, "standing still relaxes the motion more slowly");
    motion.update(pose, actor, 10);
    check(offset() == 0, "resting returns to the first key");
    actor.crouch_amount = .75F;
    pose.play_animation(0, false, 1.5F);
    motion.update(pose, actor, 0);
    check(offset() == 3, "an existing crouch immediately establishes the minimum pose");
    motion.update(pose, actor, 1);
    check(offset() == 4, "holding a crouch advances to the last key");
    pose.use_alternate_layer = false;
    motion.update(pose, actor, 0);
    pose.use_alternate_layer = true;
    actor.crouch_amount = 0;
    motion.update(pose, actor, 0);
    check(offset() == 0, "switching back starts at rest");
    actor.moving = actor.dead = true;
    motion.update(pose, actor, 1);
    check(offset() == 0, "dead characters cannot trigger motion");
}

void steps_and_rotations()
{
    auto channel = translation();
    channel.interpolation = AnimationChannel::Interpolation::Step;
    channel.times = {0, 1, 2};
    channel.values = std::vector<glm::vec3>{{0, 0, 0}, {2, 0, 0}, {4, 0, 0}};
    ModelDefinition::Source const model = animated_model({.channels = {channel}});
    ModelState instance{model.definition()};
    instance.play_animation(0, true);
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
    ModelDefinition::Source const antipodal = animated_model(
        {.channels = {{.path = AnimationChannel::Path::Rotation,
                       .times = {0, 1},
                       .values = std::vector<glm::quat>{rotation * 2.0F, -rotation * 3.0F}}}});
    ModelState turn{antipodal.definition()};
    turn.play_animation(0, true);
    turn.update_animation(0.5F);
    check(near(turn.local_transforms()[0].rotation * glm::vec3{0, 0, -1},
               rotation * glm::vec3{0, 0, -1}),
          "equivalent antipodal quaternions follow the shortest path");
    check(std::abs(glm::length(turn.local_transforms()[0].rotation) - 1) < 1e-5F,
          "sampled quaternions are normalized");

    ModelDefinition::Source const single =
        animated_model({.channels = {{.times = {0}, .values = std::vector<glm::vec3>{{1, 2, 3}}}}});
    ModelState hold{single.definition()};
    hold.play_animation(0, true);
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

    ModelDefinition::Source const model = animated_model({.channels = {translation()}});
    ModelState instance{model.definition()};
    instance.play_animation(0, true);
    instance.update_animation(0.5F);
    rejects([&] { instance.play_animation(1, true); });
    rejects([&] { instance.play_animation(0, false, -1.0F); });
    rejects([&] { instance.play_animation(0, true, std::numeric_limits<float>::infinity()); });
    rejects([&] { instance.update_animation(-1); });
    rejects([&] { instance.update_animation(std::numeric_limits<float>::quiet_NaN()); });
    rejects([&] { instance.overlay_animation(1, 0); });
    rejects([&] { instance.overlay_animation(0, -1); });
    rejects([&] { instance.overlay_animation(0, 1, -1); });
    rejects([&] { instance.overlay_animation(0, 1, 2); });
    rejects([&] { instance.overlay_animation(0, std::numeric_limits<float>::quiet_NaN()); });
    check(instance.playback()->time == 0.5 &&
              near(instance.local_transforms()[0].translation, {1, 0, 0}),
          "invalid commands preserve playback and pose");
    channel = translation();
    channel.path = AnimationChannel::Path::Scale;
    channel.times = {0, 1};
    channel.values = std::vector<glm::vec3>{{1, 1, 1}, {-1, 1, 1}};
    ModelDefinition::Source const crossing = animated_model({.channels = {channel}});
    ModelState scale{crossing.definition()};
    scale.play_animation(0, true);
    rejects([&] { scale.play_animation(0, false, 0.5F); });
    rejects([&] { scale.update_animation(0.5F); });
    rejects([&] { scale.overlay_animation(0, 0.5F); });
    check(scale.playback()->time == 0 && near(scale.local_transforms()[0].scale, {1, 1, 1}),
          "an interpolated singular scale cannot partially commit the pose or time");
}

void definition_outlives_geometry()
{
    auto const definition = [] {
        auto model = lc1::make_character_model(lc1::CharacterBody{});
        return std::move(model).definition();
    }();
    ModelState first{definition};
    ModelState second{definition};
    auto const rest = second.model_matrices();
    auto const idle = definition.find_animation("Idle").value();
    first.play_animation(idle, true);
    first.update_animation(definition.animations()[idle].duration() * .5F);
    check(first.mesh_placements().size() == 2,
          "runtime definition expands meshes after the CPU model has been destroyed");
    check(first.model_matrices() != rest && second.model_matrices() == rest,
          "animation remains independent after CPU geometry is released");
    first.reset_pose();
    check(first.model_matrices() == rest && second.model_matrices() == rest,
          "reset uses the retained default pose after CPU geometry is released");
}

void alternate_meshes()
{
    ModelDefinition const definition{2,
                                     {{.mesh_index = 0, .alternate_mesh_index = 1},
                                      {.parent_index = 0, .transform = {.translation = {0, 1, 0}}},
                                      {.parent_index = 1, .mesh_index = 0}},
                                     {{.channels = {translation()}}}};
    ModelState holding{definition};
    ModelState const empty{definition};
    holding.play_animation(0, true, 1);
    auto const rest = holding.mesh_placements();
    auto const grip = holding.node_world_matrix(1);
    holding.use_alternate_meshes = true;
    auto const drawn = holding.mesh_placements();
    check(drawn.size() == definition.draw_count() && drawn.size() == 2 && drawn[0].mesh == 1 &&
              drawn[1].mesh == 0 && empty.mesh_placements()[0].mesh == 0,
          "only this instance's switchable node changes its mesh and keeps its draw slot");
    check(drawn[0].model_matrix == rest[0].model_matrix && holding.node_world_matrix(1) == grip,
          "switching meshes preserves the animated pose and attachment");
    holding.use_alternate_meshes = false;
    check(holding.mesh_placements()[0].mesh == 0, "releasing a grip restores the default mesh");
    rejects([] { ModelDefinition{1, {{.mesh_index = 0, .alternate_mesh_index = 1}}}; });
    rejects([] { ModelDefinition{1, {{.alternate_mesh_index = 0}}}; });
    rejects([] {
        ModelDefinition::Source{std::vector<Mesh>{Mesh{{}, {}}, Mesh{{}, {}}},
                                {{.mesh_index = 0, .alternate_mesh_index = 1}},
                                {},
                                {{.node = 0,
                                  .skin = {{0}, {glm::mat4{1}}},
                                  .vertices = {},
                                  .indices = {},
                                  .influences = {}}}};
    });
}

void mesh_expansion_and_character_content()
{
    ModelDefinition::Source const model{
        std::vector<Mesh>{Mesh{{}, {}}, Mesh{{}, {}}},
        {{.transform = {.translation = {1, 0, 0}}},
         {.parent_index = 0, .transform = {.translation = {0, 2, 0}}, .mesh_index = 1},
         {.parent_index = 0, .transform = {.translation = {0, 0, 3}}, .mesh_index = 1}},
        {{.channels = {translation()}}}};
    ModelState instance{model.definition()};
    instance.play_animation(0, true);
    instance.update_animation(1);
    instance.world_transform = glm::translate(glm::mat4{1}, glm::vec3{10, 0, 0});
    auto const meshes = instance.mesh_placements();
    check(model.definition().draw_count() == 2 && meshes.size() == 2 && meshes[0].mesh == 1 &&
              meshes[1].mesh == 1,
          "mesh-less nodes are skipped and repeated mesh references produce separate draws");
    check(near(glm::vec3{meshes[0].model_matrix[3]}, {12, 2, 0}) &&
              near(glm::vec3{meshes[1].model_matrix[3]}, {12, 0, 3}),
          "animated hierarchy and external world transform are applied exactly once");
    instance.world_transform = glm::mat4{0};
    rejects([&] { instance.mesh_placements(); });
    instance.world_transform = glm::mat4{1};
    instance.set_local_transform(
        0, {.rotation = glm::angleAxis(glm::radians(90.0F), glm::vec3{0, 0, 1}),
            .scale = {0.0316F, 2, 1}});
    instance.set_local_transform(
        1, {.translation = {1, 0, 0},
            .rotation = glm::angleAxis(glm::radians(90.0F), glm::vec3{1, 0, 0})});
    auto const grip = instance.node_rotation(1);
    check(near(glm::vec3{instance.node_world_matrix(1)[3]}, {0, 0.0316F, 0}) &&
              near(grip * glm::vec3{0, 1, 0}, {0, 0, 1}) &&
              near(grip * glm::vec3{0, 0, 1}, {1, 0, 0}),
          "scaled ancestors move the hand while its orientation follows the authored rotations");

    lc1::CharacterBody const body{.half_width = 0.4F, .height = 2.1F};
    auto const character = lc1::make_character_model(body);
    ModelState character_instance{character.definition()};
    float bottom = std::numeric_limits<float>::max();
    float top = std::numeric_limits<float>::lowest();
    for (auto const &mesh : character_instance.mesh_placements())
        for (auto const &vertex : character.vertices(mesh.mesh)) {
            auto const point = mesh.model_matrix * glm::vec4{vertex.position, 1};
            bottom = std::min(bottom, point.y);
            top = std::max(top, point.y);
        }
    check(std::abs(bottom) < 1e-5F && std::abs(top - body.height) < 1e-5F,
          "articulated default pose retains the collision body's dimensions and foot origin");
}

void idle_breathing()
{
    auto const check_idle = [](ModelDefinition const &rig) {
        ModelState pose{rig};
        auto const idle = rig.find_animation("Idle").value();
        auto const eyes = rig.find_node("Eyes").value();
        auto const duration = rig.animations()[idle].duration();
        auto const rest = pose.node_world_matrix(eyes);
        bool breathing = false;
        for (int i = 0; i <= 32; ++i) {
            pose.play_animation(idle, false, duration * i / 32);
            auto const eye = pose.node_world_matrix(eyes);
            check(near(glm::normalize(glm::vec3{eye[2]}), glm::normalize(glm::vec3{rest[2]})),
                  "idle breathing keeps the head facing forward");
            breathing |= !near(glm::vec3{eye[3]}, glm::vec3{rest[3]});
        }
        check(breathing && near(glm::vec3{pose.node_world_matrix(eyes)[3]}, glm::vec3{rest[3]}),
              "the upper body breathes and returns to its resting position");
    };
    auto const placeholder = lc1::make_character_model({});
    auto const resident = lc1::make_resident_model("porter", fixtures);
    check_idle(placeholder.definition());
    check_idle(resident.definition());
}

void check_builtin_surfaces(std::string_view path,
                            std::filesystem::path const &root = "/nonexistent")
{
    lc1::ModelConfig config;
    config.path = std::string{path};
    auto const model = lc1::load_configured_model(config, root, lc1::CharacterBody{});
    check(model.mesh_count() > 0, "builtin geometry must load and have a mesh");
    for (std::size_t mesh = 0; mesh < model.mesh_count(); ++mesh) {
        auto const vertices = model.vertices(mesh);
        auto const indices = model.indices(mesh);
        check(!vertices.empty() && !indices.empty(), "builtin mesh has drawable geometry");
        for (auto const &vertex : vertices)
            check(std::isfinite(vertex.position.x) && std::isfinite(vertex.position.y) &&
                      std::isfinite(vertex.position.z) &&
                      std::abs(glm::length(vertex.normal) - 1.0F) < 0.001F,
                  "builtin vertices have finite positions and unit normals");
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            auto const &a = vertices[indices[i]];
            auto const &b = vertices[indices[i + 1]];
            auto const &c = vertices[indices[i + 2]];
            check(glm::dot(glm::cross(b.position - a.position, c.position - a.position),
                           a.normal + b.normal + c.normal) > 0,
                  "builtin triangles have area and face outward");
        }
    }
}

void flashlight_content()
{
    check_builtin_surfaces("builtin:flashlight");
}

void builtin_surfaces()
{
    for (auto path : {"builtin:resident/horse", "builtin:torch", "builtin:axe", "builtin:pickaxe",
                      "builtin:shovel", "builtin:shield", "builtin:spear", "builtin:recurve",
                      "builtin:crossbow", "builtin:broadhead", "builtin:body-armor", "builtin:lamb",
                      "builtin:grain"})
        check_builtin_surfaces(path);
}

void boxing_pose()
{
    using lc1::AttackDirection;
    ModelDefinition::Source const rig{
        std::vector<Mesh>{},
        {{.name = "spine_02"},
         {.name = "upperarm_r", .parent_index = 0, .transform = {.translation = {.2F, 1, 0}}},
         {.name = "lowerarm_r", .parent_index = 1, .transform = {.translation = {0, -.3F, 0}}},
         {.name = "hand_r", .parent_index = 2, .transform = {.translation = {0, -.3F, 0}}},
         {.name = "upperarm_l", .parent_index = 0, .transform = {.translation = {-.2F, 1, 0}}},
         {.name = "lowerarm_l", .parent_index = 4, .transform = {.translation = {0, -.3F, 0}}},
         {.name = "hand_l", .parent_index = 5, .transform = {.translation = {0, -.3F, 0}}}}};
    ModelState pose{rig.definition()};
    auto sample = [&](AttackDirection direction, float phase) {
        std::vector<std::pair<std::size_t, NodeTransform>> saved;
        lc1::apply_punch(pose, direction, phase, saved);
        auto matrices = pose.model_matrices();
        for (auto const &[joint, local] : saved)
            pose.set_local_transform(joint, local);
        return std::pair{glm::vec3{matrices[3][3]}, glm::vec3{matrices[6][3]}};
    };
    auto const guard = sample(AttackDirection::Thrust, 0);
    auto const jab = sample(AttackDirection::Thrust, 1);
    check(jab.first.z < guard.first.z && jab.second.y > .8F,
          "a straight punch extends the striking arm while guarding with the other");
    auto const left = sample(AttackDirection::Left, .5F);
    auto const right = sample(AttackDirection::Right, .5F);
    check(left.second.z < left.first.z && right.first.z < right.second.z,
          "hooks lead with the requested arm");
    check(sample(AttackDirection::Overhead, .3F).first.y >
              sample(AttackDirection::Overhead, .75F).first.y,
          "overhand strike descends through the hit window");
    check(near(sample(AttackDirection::Thrust, 2).first, {.2F, .4F, 0}),
          "recovery leaves the sampled base pose intact");
}

void resident_content()
{
    for (auto path : {"builtin:resident/merchant/0", "builtin:resident/hunter",
                      "builtin:resident/baker", "builtin:resident/farmer"})
        check_builtin_surfaces(path, fixtures);
    auto const resident = lc1::make_resident_model("porter", fixtures);
    ModelState simple{resident.definition()};
    auto const grip = *resident.definition().find_node("RightHandGrip");
    auto const right_hand = resident.definition().find_node("hand_r").value();
    auto const left_hand = resident.definition().find_node("hand_l").value();
    auto const relaxed = simple.mesh_index(right_hand);
    auto const left_mesh = simple.mesh_index(left_hand);
    auto const mount = simple.node_world_matrix(grip);
    simple.use_alternate_meshes = true;
    check(relaxed && left_mesh && simple.mesh_index(right_hand) != relaxed &&
              simple.mesh_index(left_hand) == left_mesh && simple.node_world_matrix(grip) == mount,
          "a resident closes only the tool hand without moving the mount");
    simple.use_alternate_meshes = false;
    float const rest = simple.model_matrices()[grip][3].z;
    std::vector<std::pair<std::size_t, NodeTransform>> saved;
    lc1::apply_punch(simple, lc1::AttackDirection::Thrust, 1, saved);
    check(simple.model_matrices()[grip][3].z < rest, "a resident punches forward with the grip");

    auto const walk = resident.definition().find_animation("Walk").value();
    auto const duration = resident.definition().animations()[walk].duration();
    bool left = false, right = false;
    for (int i = 0; i < 64; ++i) {
        simple.play_animation(walk, true, duration * i / 64);
        glm::vec3 lowest{std::numeric_limits<float>::max()};
        for (auto const &mesh : simple.mesh_placements())
            for (auto const &vertex : resident.vertices(mesh.mesh)) {
                auto const point = mesh.model_matrix * glm::vec4{vertex.position, 1};
                if (point.y < lowest.y)
                    lowest = glm::vec3{point};
            }
        check(std::abs(lowest.y) < .01F,
              "a walking resident keeps a sole within 1 cm of the ground");
        left |= lowest.x < 0;
        right |= lowest.x > 0;
    }
    check(left && right, "each foot supports the resident during a stride");
}

void directional_gait()
{
    auto const resident = lc1::make_resident_model("porter", fixtures);
    auto const &rig = resident.definition();
    auto const walk = rig.find_animation("Walk").value();
    auto const duration = rig.animations()[walk].duration();
    auto const hips = rig.find_node("Hips").value();
    auto const torso = rig.find_node("Torso").value();
    auto const eyes = rig.find_node("Eyes").value();
    auto const left_ankle = rig.find_node("foot_l").value();
    auto const right_ankle = rig.find_node("foot_r").value();
    auto const left_knee = rig.find_node("calf_l").value();
    auto const right_knee = rig.find_node("calf_r").value();
    auto const gait = lc1::GaitRig::bind(rig, walk).value();
    ModelState pose{rig};
    // A short backward step fits within the clearance already provided by the clip.
    auto const rest = pose.model_matrices();
    auto lowered = pose.local_transforms()[hips];
    lowered.translation.y -= .06F;
    pose.set_local_transform(hips, lowered);
    std::vector<std::pair<std::size_t, NodeTransform>> adjustments;
    gait.apply(pose, {0, 1}, .8F, 0, adjustments);
    auto const step = pose.model_matrices();
    check(near(pose.local_transforms()[hips].translation, lowered.translation),
          "a reachable backward step does not lower the hips a second time");
    auto const spacing = step[right_ankle][3].x - step[left_ankle][3].x;
    check(spacing > 0 && spacing <= rest[right_ankle][3].x - rest[left_ankle][3].x,
          "backpedalling keeps the feet inside the neutral stance");
    for (auto ankle : {left_ankle, right_ankle})
        check(std::abs(step[ankle][3].y - rest[ankle][3].y) < .0001F,
              "both feet stay grounded at the transfer of weight");

    for (auto input : {glm::vec2{0, -1}, glm::vec2{-1, -1}, glm::vec2{-1, 0}, glm::vec2{-1, 1},
                       glm::vec2{0, 1}, glm::vec2{1, 1}, glm::vec2{1, 0}, glm::vec2{1, -1}}) {
        auto const direction = glm::normalize(input);
        std::array travel{glm::vec2{0}, glm::vec2{0}};
        glm::vec2 previous{};
        int support = -1;
        for (int i = 0; i <= 64; ++i) {
            pose.play_animation(walk, true, duration * i / 64);
            std::vector<std::pair<std::size_t, NodeTransform>> saved;
            auto const look = pose.node_rotation(eyes);
            auto const chest = pose.node_rotation(torso);
            gait.apply(pose, direction, 1.75F * duration, 0.F, saved);
            auto const across = pose.node_rotation(hips) * glm::vec3{1, 0, 0};
            if (input.x != 0 && input.y != 0) {
                float const sign = -input.x * input.y;
                auto const turn = pose.node_rotation(torso) * glm::inverse(chest);
                auto const shoulder = turn * glm::vec3{1, 0, 0};
                check(sign * across.z > .5F && sign * shoulder.z > .25F &&
                          std::abs(shoulder.z) < std::abs(across.z),
                      "diagonals turn the pelvis and chest together, with less turn at the "
                      "shoulders");
            }
            check(std::abs(glm::dot(look, pose.node_rotation(eyes))) > .99999F,
                  "steering keeps the original gaze");
            auto const matrices = pose.model_matrices();
            auto const &left = matrices[left_ankle][3];
            auto const &right = matrices[right_ankle][3];
            check(glm::dot(across, glm::vec3{right - left}) > 0 &&
                      glm::dot(across,
                               glm::vec3{matrices[right_knee][3] - matrices[left_knee][3]}) > 0,
                  "side steps keep the feet and knees from crossing");
            // Follow the lower ankle, excluding the instant when weight transfers.
            int const planted = left.y < right.y ? 0 : 1;
            auto const &foot = planted == 0 ? left : right;
            glm::vec2 const position{foot.x, foot.z};
            if (planted == support)
                travel[planted] += position - previous;
            previous = position;
            support = planted;
        }
        // A planted foot moves opposite the body, within its 45-degree direction sector.
        for (auto const delta : travel)
            check(glm::dot(-direction, delta) > glm::length(delta) * std::cos(glm::radians(22.5F)),
                  "both supporting feet track the requested travel direction");
    }
}

void gait_binding()
{
    // Neither the names above the ankles nor the import scale identify the character.
    auto const pitch = [](float a) { return glm::angleAxis(a, glm::vec3{1, 0, 0}); };
    auto const cycle = [&](std::string name, float sign) {
        return AnimationClip{
            .name = std::move(name),
            .channels = {{.node = 2,
                          .path = AnimationChannel::Path::Rotation,
                          .times = {0, .5F, 1},
                          .values = std::vector{pitch(.25F * sign), pitch(-.25F * sign),
                                                pitch(.25F * sign)}},
                         {.node = 5,
                          .path = AnimationChannel::Path::Rotation,
                          .times = {0, .5F, 1},
                          .values = std::vector{pitch(-.25F * sign), pitch(.25F * sign),
                                                pitch(-.25F * sign)}}}};
    };
    for (float scale : {1.F, .01F}) {
        ModelDefinition const model{
            0,
            {{.name = "Import", .transform = {.scale = glm::vec3{scale}}},
             {.name = "Body",
              .parent_index = 0,
              .transform = {.translation = glm::vec3{0, 1.08F, 0} / scale}},
             {.parent_index = 1, .transform = {.translation = glm::vec3{-.1F, 0, 0} / scale}},
             {.parent_index = 2, .transform = {.translation = glm::vec3{0, -.55F, 0} / scale}},
             {.name = "foot_l",
              .parent_index = 3,
              .transform = {.translation = glm::vec3{0, -.45F, 0} / scale}},
             {.parent_index = 1, .transform = {.translation = glm::vec3{.1F, 0, 0} / scale}},
             {.parent_index = 5, .transform = {.translation = glm::vec3{0, -.45F, 0} / scale}},
             {.name = "foot_r",
              .parent_index = 6,
              .transform = {.translation = glm::vec3{0, -.55F, 0} / scale}}},
            {cycle("First", 1), cycle("Second", -1)}};
        ModelState pose{model};
        auto const gait = lc1::GaitRig::bind(model, 0, 1).value();
        auto const rest = pose.model_matrices();
        std::vector<std::pair<std::size_t, NodeTransform>> saved;
        gait.apply(pose, {0, -1}, 0, .25F, saved);
        auto const crouched = pose.model_matrices();
        check(std::abs(rest[1][3].y - crouched[1][3].y - .25F) < 1.e-5F &&
                  near(rest[4][3], crouched[4][3]) && near(rest[7][3], crouched[7][3]),
              "crouch displacement is in model metres and both feet stay put");
        for (std::size_t clip : {0U, 1U}) {
            auto const support = clip == 0 ? 4 : 7;
            auto const at = [&](float time) {
                pose.play_animation(clip, true, time);
                saved.clear();
                gait.apply(pose, {0, 1}, .8F, 0, saved);
                return glm::vec3{pose.model_matrices()[support][3]};
            };
            auto const start = at(0);
            auto const next = at(.1F);
            check(near(start, next + glm::vec3{0, 0, .08F}),
                  "the initial support foot follows the clip when the leading side changes");
        }
    }
    ModelDefinition const incomplete{0, {{.name = "foot_l"}, {.name = "foot_r"}}};
    check(!lc1::GaitRig::bind(incomplete), "unconnected feet leave the sampled animation alone");
}

void crouching_gait()
{
    auto const resident = lc1::make_resident_model("porter", fixtures);
    auto const &model = resident.definition();
    auto const walk = model.find_animation("Walk").value();
    auto const work = model.find_animation("Work").value();
    auto const gait = lc1::GaitRig::bind(model, walk).value();
    auto const eyes = model.find_node("Eyes").value();
    ModelState pose{model};
    pose.play_animation(walk, true);
    std::vector<std::pair<std::size_t, NodeTransform>> saved;
    auto const restore = [&] {
        while (!saved.empty()) {
            auto const &[node, local] = saved.back();
            pose.set_local_transform(node, local);
            saved.pop_back();
        }
    };
    for (int i = 0; i < 16; ++i) {
        pose.update_animation(model.animations()[walk].duration() / 16);
        auto const time = pose.playback()->time;
        auto const base = pose.model_matrices();
        gait.crouch(pose, work, .0001F, saved);
        auto const start = pose.model_matrices();
        for (auto node : {eyes, model.find_node("hand_r").value()})
            check(glm::distance(start[node][3], base[node][3]) < .001F,
                  "entering crouch leaves the head and swinging hand continuous");
        restore();
        gait.crouch(pose, work, 1, saved);
        auto const bent = pose.model_matrices();
        check(pose.playback()->animation == walk && pose.playback()->time == time &&
                  bent[eyes][3].y < base[eyes][3].y,
              "a crouch clip bends the upper body without restarting the walk");
        for (auto const &leg : gait.legs)
            check(near(base[leg.ankle][3], bent[leg.ankle][3]) &&
                      near(base[leg.ankle][2], bent[leg.ankle][2]),
                  "the crouch retains each planted or swinging foot and its orientation");
        restore();
        check(pose.model_matrices() == base, "restoring the overlay recovers the unmodified gait");
    }
}

void hand_placement()
{
    ModelDefinition const model{
        0,
        {{.name = "shoulder", .transform = {.translation = {.2F, 1.4F, 0}}},
         {.name = "elbow", .parent_index = 0, .transform = {.translation = {0, -.32F, 0}}},
         {.name = "hand_r", .parent_index = 1, .transform = {.translation = {0, 0, -.25F}}},
         {.name = "socket", .parent_index = 2, .transform = {.translation = {0, 0, -.09F}}}}};
    auto const hand = lc1::HandRig::bind(model, 3, false).value();
    ModelState pose{model};
    pose.world_transform = glm::scale(
        glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{3, 2, 1}), .7F, glm::vec3{0, 1, 0}),
        glm::vec3{1.35F});
    auto const rest = pose.model_matrices();
    auto const target = glm::vec3{pose.world_transform * glm::vec4{.22F, 1.32F, -.44F, 1}};
    auto const shaft = glm::normalize(glm::vec3{1, 1, 0});
    lc1::SavedPose saved;
    auto const held = hand.reach(pose, target, shaft, saved);
    auto const socket = pose.node_world_matrix(3);
    check(near(socket[3], target) && near(held, target) &&
              near(glm::normalize(glm::vec3{socket[1]}), shaft),
          "an offset palm reaches the grip and turns with its shaft in world space");
    auto const far = hand.reach(pose, {4, 2, -4}, shaft, saved);
    auto const extended = pose.model_matrices();
    check(std::abs(glm::distance(extended[2][3], extended[0][3]) - .57F) < 1.e-5F &&
              near(far, pose.node_world_matrix(3)[3]),
          "an unreachable grip stops at full arm extension and reports the actual palm");
    while (!saved.empty()) {
        auto const &[node, local] = saved.back();
        pose.set_local_transform(node, local);
        saved.pop_back();
    }
    check(pose.model_matrices() == rest,
          "unequipping leaves the arm and hand in their sampled pose");
}

void shared_grip()
{
    // Two out-of-reach targets on a rigid handle. Moving either one to its nearest
    // reachable point alone would still leave the opposite hand behind.
    ModelDefinition const model{
        0,
        {{.transform = {.translation = {-.25F, 1.4F, 0}}},
         {.parent_index = 0, .transform = {.translation = {0, -.3F, 0}}},
         {.name = "hand_l", .parent_index = 1, .transform = {.translation = {0, 0, -.3F}}},
         {.transform = {.translation = {.25F, 1.4F, 0}}},
         {.parent_index = 3, .transform = {.translation = {0, -.3F, 0}}},
         {.name = "hand_r", .parent_index = 4, .transform = {.translation = {0, 0, -.3F}}},
         {.name = "RightHandGrip",
          .parent_index = 5,
          .transform = {.translation = {0, 0, -.08F}}}}};
    auto const left = lc1::HandRig::bind(model, 6, true).value();
    auto const right = lc1::HandRig::bind(model, 6, false).value();
    ModelState pose{model};
    lc1::SavedPose saved;
    glm::vec3 const a{-.06F, 1.4F, -1}, b{.06F, 1.4F, -1}, axis{0, 1, 0};
    auto const origin = left.reach(pose, a, axis, saved, lc1::HandRig::Contact{&right, b, axis});
    auto const l = glm::vec3{pose.node_world_matrix(2) * glm::vec4{0, 0, -.08F, 1}};
    auto const r = glm::vec3{pose.node_world_matrix(6)[3]};
    check(near(origin, l) && near(r - l, b - a) && l.z > a.z &&
              std::abs(glm::distance(pose.node_world_matrix(0)[3], pose.node_world_matrix(2)[3]) -
                       .6F) < 1.e-5F &&
              std::abs(glm::distance(pose.node_world_matrix(3)[3], pose.node_world_matrix(5)[3]) -
                       .6F) < 1.e-5F,
          "both palms move the rigid handle together to their shared reach limit");
}

static ModelDefinition placement_model()
{
    // Both ankles are 8 cm above the sole. The foot joints use different axes.
    return {0,
            {{.transform = {.translation = {0, 1.08F, 0}}},
             {.parent_index = 0, .transform = {.translation = {-.1F, 0, 0}}},
             {.parent_index = 1, .transform = {.translation = {0, -.5F, 0}}},
             {.name = "foot_l", .parent_index = 2, .transform = {.translation = {0, -.5F, 0}}},
             {.parent_index = 0, .transform = {.translation = {.1F, 0, 0}}},
             {.parent_index = 4, .transform = {.translation = {0, -.5F, 0}}},
             {.name = "foot_r",
              .parent_index = 5,
              .transform = {.translation = {0, -.5F, 0},
                            .rotation = glm::angleAxis(.7F, glm::vec3{1, 0, 0})}}}};
}

static lc1::Continent placement_world()
{
    return lc1::Continent{{.origin = {-32, -32},
                           .tile_size = 16,
                           .tiles = std::vector(4, std::vector<lc1::TileData>(4)),
                           .spawn = {-12, 0, -12},
                           .patches = {},
                           .blocks = {},
                           .locations = {},
                           .roads = {},
                           .hills = {{{16, 0}, 16, 8}}}};
}

void terrain_foot_placement()
{
    auto const model = placement_model();
    auto const gait = lc1::GaitRig::bind(model).value();
    ModelState pose{model};
    auto const rest = pose.model_matrices();
    auto const world = placement_world();
    lc1::Terrain terrain;
    terrain.set_structures({{{-7, 0, -1}, {-5, .24F, 0}}, {{-7, 2, -1}, {-5, 2.2F, 1}}});
    lc1::WorldCollision const collision{world, {}, {}, &terrain};
    lc1::CharacterBody const body{.step_height = .3F, .ground_snap_distance = .3F};
    lc1::SavedPose saved;
    gait.place_feet(pose, collision, glm::translate(glm::mat4{1}, glm::vec3{-6, 0, 3}), body,
                    saved);
    check(pose.model_matrices() == rest, "level ground preserves the authored pose exactly");

    // Facing -X, the right foot is on the step and the left one over the lower floor.
    auto const transform = glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{-6, .24F, 0}),
                                       glm::radians(90.F), glm::vec3{0, 1, 0});
    auto airborne = transform;
    airborne[3].y += .04F;
    gait.place_feet(pose, collision, airborne, body, saved);
    check(pose.model_matrices() == rest, "a jump within snapping distance does not plant the feet");
    auto ledge = transform;
    ledge[3].y = 2.2F;
    ledge[3].z = 1;
    gait.place_feet(pose, collision, ledge, body, saved);
    check(pose.model_matrices() == rest, "an unreachable floor does not pull a foot off a ledge");

    gait.place_feet(pose, collision, transform, body, saved);
    auto const planted = pose.model_matrices();
    check(near(planted[3][3], {-.1F, -.16F, 0}) && near(planted[6][3], rest[6][3]) &&
              planted[0][3].y < rest[0][3].y,
          "the pelvis lowers to reach the lower tread while the other foot stays on the step");
    while (!saved.empty()) {
        auto const &[node, local] = saved.back();
        pose.set_local_transform(node, local);
        saved.pop_back();
    }
    check(pose.model_matrices() == rest, "the next sample starts without terrain offsets");

    auto hip = pose.local_transforms()[1];
    hip.rotation = glm::angleAxis(.42F, glm::vec3{1, 0, 0});
    pose.set_local_transform(1, hip);
    auto const lifted = pose.model_matrices()[3];
    gait.place_feet(pose, collision, transform, body, saved);
    auto const swing = pose.model_matrices()[3];
    check(near(swing[3], glm::vec3{lifted[3]} - glm::vec3{0, .24F, 0}) && near(swing[2], lifted[2]),
          "a swinging foot keeps its clearance and rotation relative to the lower tread");
}

void slope_foot_placement()
{
    auto const model = placement_model();
    auto const gait = lc1::GaitRig::bind(model).value();
    ModelState pose{model};
    auto const world = placement_world();
    lc1::WorldCollision const collision{world};
    auto const transform = glm::scale(glm::rotate(glm::translate(glm::mat4{1}, glm::vec3{8, 2, 0}),
                                                  glm::radians(180.F), glm::vec3{0, 1, 0}),
                                      glm::vec3{1.5F});
    lc1::CharacterBody const body{.step_height = .3F, .ground_snap_distance = .3F};
    lc1::SavedPose saved;
    gait.place_feet(pose, collision, transform, body, saved);
    auto const planted = pose.model_matrices();
    for (auto const &leg : gait.legs) {
        auto const point = transform * glm::vec4{leg.rest, 1};
        auto const floor = collision.support_below({point.x, 2.3F, point.z}, .6F).value();
        auto const ankle = transform * planted[leg.ankle];
        auto const up = glm::inverse(leg.flat) * glm::vec3{0, 1, 0};
        auto const sole = glm::vec3{ankle * glm::vec4{-.08F * up, 1}};
        auto const normal = glm::normalize(glm::mat3{ankle} * up);
        check(glm::distance(sole, glm::vec3{point.x, floor.height, point.z}) < .001F &&
                  near(normal, floor.normal),
              "each sole follows the slope in world space after body yaw and scaling");
    }
}

void gait_foot_placement()
{
    ModelDefinition::Source const rig{
        std::vector<Mesh>{},
        {{.name = "pelvis", .transform = {.translation = {0, 1.08F, 0}}},
         {.name = "thigh_l", .parent_index = 0, .transform = {.translation = {-.1F, 0, 0}}},
         {.name = "calf_l", .parent_index = 1, .transform = {.translation = {0, -.5F, 0}}},
         {.name = "foot_l", .parent_index = 2, .transform = {.translation = {0, -.5F, 0}}},
         {.name = "thigh_r", .parent_index = 0, .transform = {.translation = {.1F, 0, 0}}},
         {.name = "calf_r", .parent_index = 4, .transform = {.translation = {0, -.5F, 0}}},
         {.name = "foot_r", .parent_index = 5, .transform = {.translation = {0, -.5F, 0}}},
         {.name = "ball_l", .parent_index = 3, .transform = {.translation = {0, -.05F, -.17F}}}}};
    auto const gait = lc1::GaitRig::bind(rig.definition()).value();
    ModelState pose{rig.definition()};
    auto const idle = pose.model_matrices();
    std::vector<std::pair<std::size_t, NodeTransform>> saved;
    std::vector<NodeTransform> previous(std::from_range, pose.local_transforms());
    // The body travelled forward 12 cm. The original planted foot should
    // be at the same point in the world throughout the transition.
    previous[0].translation.z = -.12F;
    lc1::blend_gait(pose, &gait, previous, .5F, glm::vec2{0, -.12F}, saved);
    check(near(pose.model_matrices()[3][3], idle[3][3]),
          "start preserves the planted foot in world space");

    // Both poses put the ball of the foot at the same height, one with the heel raised.
    pose.reset_pose();
    saved.clear();
    previous.assign_range(pose.local_transforms());
    auto const tilt = glm::angleAxis(-.45F, glm::vec3{1, 0, 0});
    auto const pivot = previous[7].translation;
    previous[0].translation += pivot - tilt * pivot;
    previous[3].rotation = tilt;
    lc1::blend_gait(pose, &gait, previous, .5F, glm::vec2{}, saved);
    check(std::abs(pose.model_matrices()[7][3].y - idle[7][3].y) < 1.e-5F,
          "a heel roll preserves the height of the planted forefoot");

    for (bool left : {true, false}) {
        pose.reset_pose();
        saved.clear();
        previous.assign_range(pose.local_transforms());
        previous[0].translation.z = .12F;
        previous[left ? 1 : 4].rotation = glm::angleAxis(.34F, glm::vec3{1, 0, 0});
        auto const rear = left ? 6 : 3;
        auto const front = left ? 3 : 6;
        for (std::size_t i = 0; i < previous.size(); ++i)
            pose.set_local_transform(i, previous[i]);
        auto const before = pose.model_matrices();
        auto const stop = gait.plan_stop(pose, {0, -1});
        auto const reverse = gait.plan_stop(pose, {0, 1});
        check(stop && stop->left == left && reverse && reverse->left != left,
              "the leading foot is determined along the direction of travel");
        auto const settle = [&](float progress) {
            pose.reset_pose();
            saved.clear();
            lc1::blend_gait(pose, &gait, previous, progress, glm::vec2{}, saved, stop);
            return pose.model_matrices();
        };
        auto const first = settle(.25F);
        check(near(first[rear][3], before[rear][3]) && first[front][3].y > idle[front][3].y,
              "the planted leg supports the body until the leading foot lands");
        auto const loaded = settle(.55F);
        auto const &hips = loaded[0][3];
        auto const &support = loaded[front][3];
        check(loaded[rear][3].y > idle[rear][3].y &&
                  std::abs(hips.x - support.x) < std::abs(hips.x - loaded[rear][3].x) &&
                  std::abs(hips.z - support.z) < std::abs(hips.z - loaded[rear][3].z),
              "the hips follow the loaded foot both sideways and along the stride");
        auto const second = settle(.75F);
        auto const end = settle(1.F);
        check(near(second[front][3], end[front][3]) && second[rear][3].y > idle[rear][3].y,
              "only the trailing foot steps in after the weight transfer");
        check(std::abs(end[front][3].z - before[front][3].z) < 1.e-5F &&
                  end[rear][3].z < before[rear][3].z && end[rear][3].z > end[front][3].z &&
                  std::abs(end[rear][3].y - idle[rear][3].y) < 1.e-5F,
              "the leading foot holds its landing instead of taking a step back");
        auto const &rest = end[0][3];
        check((rest.x - end[front][3].x) * (rest.x - end[rear][3].x) < 0 &&
                  rest.z > end[front][3].z && rest.z < end[rear][3].z,
              "the hips settle between the two feet after the closing step");
        pose.reset_pose();
        saved.clear();
        lc1::blend_gait(pose, &gait, pose.local_transforms(), 1.F, glm::vec2{}, saved, stop);
        auto const standing = pose.model_matrices();
        check(near(standing[front][3], end[front][3]) && near(standing[rear][3], end[rear][3]),
              "idle keeps both footprints after the previous walk pose is discarded");
    }
}

void guard_pose()
{
    // A long forearm and a shoulder set behind the eyes can put a raised grip in the camera.
    ModelDefinition::Source const rig{
        std::vector<Mesh>{},
        {{.name = "spine_02"},
         {.name = "Eyes", .parent_index = 0, .transform = {.translation = {0, 1.3F, 0}}},
         {.name = "upperarm_r", .parent_index = 0, .transform = {.translation = {.45F, 1.1F, .3F}}},
         {.name = "lowerarm_r", .parent_index = 2, .transform = {.translation = {0, -.4F, 0}}},
         {.name = "hand_r", .parent_index = 3, .transform = {.translation = {0, -.55F, 0}}}}};
    auto grip = [&](lc1::GuardDirection direction) {
        ModelState pose{rig.definition()};
        auto const eyes = pose.model_matrices()[1];
        std::vector<std::pair<std::size_t, NodeTransform>> saved;
        lc1::apply_guard(pose, lc1::combat::guard_axis(direction), 1, saved);
        auto const matrices = pose.model_matrices();
        auto const hand = matrices[4][3];
        check(
            matrices[1] == eyes && hand.z < eyes[3].z && hand.y < eyes[3].y &&
                hand.y > matrices[3][3].y,
            "the guard raises the grip in front of and below the eyes without turning the camera");
        return hand;
    };
    using enum lc1::GuardDirection;
    check(grip(Left).x < grip(Right).x && grip(High).y > grip(Low).y,
          "the hand moves toward the chosen defense");
}

void player_nod_clip()
{
    auto const model = lc1::make_character_model(lc1::CharacterBody{});
    auto const clips = model.definition().animations();
    auto const clip = std::ranges::find(clips, "Nod", &AnimationClip::name);
    check(clip != clips.end() && clip->duration() > 0, "placeholder provides a playable nod clip");
    ModelState player{model.definition()};
    ModelState npc{model.definition()};
    auto const head = model.definition().find_node("Head");
    check(head.has_value(), "nod animation has a head mount");
    auto const resting = player.local_transforms()[*head].rotation * glm::vec3{0, 0, -1};
    check(!player.playback(), "player starts without automatic animation playback");
    player.play_animation(static_cast<std::size_t>(clip - clips.begin()), false);
    int nods = 0;
    bool was_down = false;
    for (int sample = 0; sample < 120; ++sample) {
        player.update_animation(clip->duration() / 120.0);
        auto const forward = player.local_transforms()[*head].rotation * glm::vec3{0, 0, -1};
        bool const down = forward.y < resting.y - 0.01F;
        if (down && !was_down)
            ++nods;
        was_down = down;
        check(near(player.local_transforms()[0].translation, {0, 0, 0}) &&
                  near(player.local_transforms()[0].scale, {1, 1, 1}),
              "nodding leaves the body transform unchanged");
        check(near(npc.local_transforms()[*head].rotation * glm::vec3{0, 0, -1}, resting),
              "player nodding does not change another instance's pose");
    }
    check(nods == 2, "the nod action performs two distinct nods");
    check(near(player.local_transforms()[*head].rotation * glm::vec3{0, 0, -1}, resting),
          "the nod sequence returns to its resting pose");
    for (int sample = 0; sample < 120; ++sample) {
        player.update_animation(clip->duration() / 120.0);
        check(near(player.local_transforms()[*head].rotation * glm::vec3{0, 0, -1}, resting),
              "completed nodding does not repeat");
    }
}

void imported_player_and_weapon()
{
    auto const root = fixtures;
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
    ModelState player{barrel.definition()};
    glm::vec3 minimum{std::numeric_limits<float>::max()};
    glm::vec3 maximum{std::numeric_limits<float>::lowest()};
    for (auto const &draw : player.mesh_placements())
        for (auto const &vertex : barrel.vertices(draw.mesh)) {
            auto const point = glm::vec3{draw.model_matrix * glm::vec4{vertex.position, 1}};
            minimum = glm::min(minimum, point);
            maximum = glm::max(maximum, point);
        }
    check(near(minimum, {-body.half_width, 0, -body.half_width}) &&
              near(maximum, {body.half_width, body.height, body.half_width}),
          "imported barrel is centred, grounded and fitted to the player's collision body");
    auto const eyes = barrel.definition().find_node("Eyes");
    check(eyes && near(glm::vec3{player.node_world_matrix(*eyes)[3]}, {0, body.eye_height, 0}),
          "import normalization does not scale the eye mount");

    auto const weapon = lc1::load_configured_model(read("weapon-model.yaml"), root, body);
    ModelState instance{weapon.definition()};
    auto const grip = *weapon.definition().find_node("Grip");
    auto const mesh = *weapon.definition().find_node("KingdomLongsword");
    auto const rest = instance.node_world_matrix(mesh);
    auto const grip_position = instance.node_world_matrix(grip)[3];
    instance.play_animation(0, false);
    instance.update_animation(0.28F);
    auto const moving = instance.node_world_matrix(mesh);
    check(!near(glm::vec3{rest[1]}, glm::vec3{moving[1]}) &&
              near(glm::vec3{instance.node_world_matrix(grip)[3]}, glm::vec3{grip_position}),
          "weapon swings around its fixed grip");
    auto const mount = *barrel.definition().find_node("RightHandGrip");
    player.world_transform = glm::translate(glm::mat4{1}, glm::vec3{5, 2, -3}) *
                             glm::rotate(glm::mat4{1}, glm::radians(90.0F), glm::vec3{0, 1, 0});
    auto const world = player.node_world_matrix(mount);
    instance.world_transform = world;
    auto const followed = instance.node_world_matrix(mesh);
    instance.world_transform = glm::mat4{1};
    check(near(glm::vec3{followed[3]}, glm::vec3{world * moving[3]}),
          "weapon pose follows the player's translation and yaw");
    instance.update_animation(1);
    instance.update_animation(1);
    check(near(glm::vec3{instance.node_world_matrix(mesh)[1]}, glm::vec3{rest[1]}),
          "single swing finishes in the resting pose without looping");
    instance.play_animation(0, false);
    check(instance.playback()->time == 0, "another click restarts the swing");

    auto textured_config = read("weapon-model.yaml");
    textured_config.path = std::string{"textured-prop.obj"};
    textured_config.material.value().normal_texture = std::string{"normal.png"};
    auto const textured = lc1::load_configured_model(textured_config, root, body);
    check(std::ranges::all_of(
              textured.vertices(0),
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
    config.first_person_hidden_nodes = std::vector<std::string>{"Head"};
    auto const with_head_mask = config.asset();
    config.motion_profile = lc1::MotionProfile::Remiel;
    check(config.asset() == with_head_mask, "motion profiles share the same GPU asset");
    auto const mask =
        lc1::first_person_hidden_nodes(config.first_person_hidden_nodes.value(), nodes);
    check(!mask[0] && mask[1] && mask[2] && !mask[3],
          "head visibility includes descendants but retains torso and hands");
    config.first_person_hidden_nodes = std::vector<std::string>{};
    check(config.asset() != with_head_mask, "first-person triangle masks distinguish GPU assets");
    auto const all_visible =
        lc1::first_person_hidden_nodes(config.first_person_hidden_nodes.value(), nodes);
    check(std::ranges::none_of(all_visible, [](bool hidden) { return hidden; }),
          "empty first-person mask retains all nodes");
}

} // namespace tests
