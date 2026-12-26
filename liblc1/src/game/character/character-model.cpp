#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/scene/model-state.hpp"

#include <glm/gtx/quaternion.hpp>

#include <array>
#include <cmath>
#include <utility>

namespace lc1 {
namespace {
// Closed surfaces of revolution, shared by the wooden shaft and flame silhouette.
scene::ModelDefinition::Source revolved_model(std::span<glm::vec2 const> profile, glm::vec3 color)
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    constexpr unsigned sides = 12;
    for (std::size_t ring = 1; ring < profile.size(); ++ring) {
        auto const bottom = profile[ring - 1];
        auto const top = profile[ring];
        for (unsigned side = 0; side < sides; ++side) {
            float const a = glm::two_pi<float>() * static_cast<float>(side) / sides;
            float const b = glm::two_pi<float>() * static_cast<float>(side + 1) / sides;
            auto const base = static_cast<std::uint32_t>(vertices.size());
            for (auto const sample :
                 std::array{glm::vec3{bottom.x, bottom.y, a}, glm::vec3{top.x, top.y, a},
                            glm::vec3{top.x, top.y, b}, glm::vec3{bottom.x, bottom.y, b}}) {
                auto const normal = glm::normalize(
                    glm::vec3{(top.y - bottom.y) * std::cos(sample.z), bottom.x - top.x,
                              (top.y - bottom.y) * std::sin(sample.z)});
                vertices.push_back({.position = {sample.x * std::cos(sample.z), sample.y,
                                                 sample.x * std::sin(sample.z)},
                                    .normal = normal,
                                    .color = color,
                                    .uv = {0.5F, 0.5F}});
            }
            for (auto const index : {0U, 1U, 2U, 0U, 2U, 3U})
                indices.push_back(base + index);
        }
    }
    return scene::ModelDefinition::Source{std::move(vertices), std::move(indices)};
}
} // namespace

RemielMotion::RemielMotion(scene::ModelDefinition const &model)
{
    // Called only for the explicitly selected Remiel asset.
    head_ = model.find_node("頭");
    torso_ = model.find_node("上半身2");
    for (auto const &[name, auxiliary] :
         std::array{std::pair{"左胸", "左胸補助"}, std::pair{"右胸", "右胸補助"}}) {
        auto const node = model.find_node(name);
        if (!node)
            throw Error("Remiel is missing secondary-motion joint {}", name);
        springs_.push_back({.node = *node, .auxiliary = model.find_node(auxiliary)});
    }
    // The index remains extended; other fingers curl independently around their local Z axes.
    for (auto const &[name, angles] : std::array{
             std::pair{"右腕", glm::vec3{-65, -15, 65}}, std::pair{"右ひじ", glm::vec3{-35, 0, 0}},
             std::pair{"右手首", glm::vec3{0, 0, -12}}, std::pair{"右人指１", glm::vec3{0}},
             std::pair{"右人指２", glm::vec3{0}}, std::pair{"右人指３", glm::vec3{0}},
             std::pair{"右中指１", glm::vec3{0, 0, 65}}, std::pair{"右中指２", glm::vec3{0, 0, 85}},
             std::pair{"右中指３", glm::vec3{0, 0, 55}}, std::pair{"右薬指１", glm::vec3{0, 0, 70}},
             std::pair{"右薬指２", glm::vec3{0, 0, 90}}, std::pair{"右薬指３", glm::vec3{0, 0, 55}},
             std::pair{"右小指１", glm::vec3{0, 0, 75}}, std::pair{"右小指２", glm::vec3{0, 0, 85}},
             std::pair{"右小指３", glm::vec3{0, 0, 55}},
             std::pair{"右親指１", glm::vec3{25, -15, 30}},
             std::pair{"右親指２", glm::vec3{0, 0, 35}}})
        if (auto const node = model.find_node(name))
            pointing_pose_.emplace_back(*node, angles);
    for (auto const &[joint, end] :
         std::array{std::pair{"右腕", "右ひじ"}, std::pair{"右ひじ", "右手首"},
                    std::pair{"右手首", "右人差指先"}}) {
        auto const node = model.find_node(joint);
        auto const tip = model.find_node(end);
        if (node && tip)
            pointing_chain_.emplace_back(*node, *tip);
    }
}

void RemielMotion::restore(scene::ModelState &pose)
{
    // Remove last frame's presentation layers before resampling sparse animation channels.
    for (std::size_t i = 0; i < base_pose_.size(); ++i)
        pose.set_local_transform(i, base_pose_[i]);
}

void RemielMotion::update(scene::ModelState &pose, glm::mat4 const &world, float delta_seconds,
                          bool idle, bool dead, bool pointing, glm::vec3 point_direction,
                          float prone_amount)
{
    base_pose_.assign(pose.local_transforms().begin(), pose.local_transforms().end());
    time_ = std::fmod(time_ + delta_seconds, 120.0F);
    if (!dead) {
        if (idle && torso_) {
            auto transform = pose.local_transforms()[*torso_];
            transform.translation.y += 0.018F * std::sin(time_ * glm::two_pi<float>() / 4);
            transform.rotation *=
                glm::angleAxis(glm::radians(0.65F * std::sin(time_ * glm::two_pi<float>() / 7.5F)),
                               glm::vec3{0, 0, 1});
            pose.set_local_transform(*torso_, transform);
        }
        if (idle && head_) {
            auto transform = pose.local_transforms()[*head_];
            transform.rotation *=
                glm::angleAxis(glm::radians(3.0F * std::sin(time_ * glm::two_pi<float>() / 10)),
                               glm::vec3{0, 1, 0});
            pose.set_local_transform(*head_, transform);
        }
        if (pointing)
            for (auto const &[node, angles] : pointing_pose_) {
                auto transform = pose.local_transforms()[node];
                transform.rotation = pose.definition().nodes()[node].transform.rotation *
                                     glm::quat{glm::radians(angles)};
                pose.set_local_transform(node, transform);
            }
        if (pointing) {
            // Aim each segment in camera-forward world space, rather than guessing Euler
            // angles in PMX's imported joint axes. Parent rotations and import correction
            // are included, so the arm and index remain aligned when the body turns.
            auto const forward = point_direction;
            for (auto const &[joint, tip] : pointing_chain_) {
                auto const matrices = pose.model_matrices();
                auto const parent = pose.definition().nodes()[joint].parent_index;
                auto const inverse_parent =
                    glm::inverse(glm::mat3{world * (parent ? matrices[*parent] : glm::mat4{1})});
                auto const segment = glm::vec3{world * (matrices[tip][3] - matrices[joint][3])};
                auto transform = pose.local_transforms()[joint];
                transform.rotation =
                    glm::normalize(glm::rotation(glm::normalize(inverse_parent * segment),
                                                 glm::normalize(inverse_parent * forward)) *
                                   transform.rotation);
                pose.set_local_transform(joint, transform);
            }
        }
        // A short, frame-rate independent pose filter softens clip changes and crouch edges.
        // The unfiltered animation is restored next frame, so this never feeds back into clips.
        if (initialized_ && delta_seconds > 0 && delta_seconds <= 0.25F) {
            auto const blend = 1 - std::exp(-delta_seconds / 0.065F);
            for (std::size_t i = 0; i < displayed_pose_.size(); ++i) {
                auto target = pose.local_transforms()[i];
                target.translation =
                    glm::mix(displayed_pose_[i].translation, target.translation, blend);
                target.rotation =
                    glm::normalize(glm::slerp(displayed_pose_[i].rotation, target.rotation, blend));
                target.scale = glm::mix(displayed_pose_[i].scale, target.scale, blend);
                pose.set_local_transform(i, target);
            }
        }
    }
    displayed_pose_.assign(pose.local_transforms().begin(), pose.local_transforms().end());
    auto const matrices = pose.model_matrices();
    for (auto &spring : springs_) {
        auto const parent = pose.definition().nodes()[spring.node].parent_index;
        auto const parent_world = world * (parent ? matrices[*parent] : glm::mat4{1});
        auto const anchor = glm::vec3{world * matrices[spring.node][3]};
        auto const unit = glm::length(glm::vec3{parent_world[1]});
        auto const travel = anchor - spring.previous_anchor;
        if (!initialized_ || dead || prone_amount > 0 || delta_seconds > 0.25F ||
            glm::length(travel) > unit * 3) {
            spring.offset = spring.velocity = spring.previous_velocity = glm::vec3{0};
        }
        else if (delta_seconds > 0) {
            auto const anchor_velocity = travel / delta_seconds;
            spring.velocity -= 1.5F * (anchor_velocity - spring.previous_velocity);
            spring.previous_velocity = anchor_velocity;
            auto const steps = static_cast<int>(std::ceil(delta_seconds * 120));
            auto const step = delta_seconds / static_cast<float>(steps);
            // Approximately 1.3 Hz with a slow, underdamped return. Integrate in world space so
            // turns, starts, stops and animated torso motion all produce inertia.
            for (int i = 0; i < steps; ++i) {
                spring.velocity += (-65.0F * spring.offset - 2.2F * spring.velocity) * step;
                spring.offset += spring.velocity * step;
                auto const limit = unit * 0.75F;
                auto const distance = glm::length(spring.offset);
                if (distance > limit) {
                    auto const normal = spring.offset / distance;
                    spring.offset = normal * limit;
                    spring.velocity -= normal * std::max(0.0F, glm::dot(spring.velocity, normal));
                }
            }
        }
        spring.previous_anchor = anchor;
        auto transform = pose.local_transforms()[spring.node];
        transform.translation +=
            glm::vec3{glm::inverse(parent_world) * glm::vec4{spring.offset, 0}};
        pose.set_local_transform(spring.node, transform);
        if (spring.auxiliary) {
            auto const auxiliary_parent = pose.definition().nodes()[*spring.auxiliary].parent_index;
            auto const auxiliary_world =
                world * (auxiliary_parent ? matrices[*auxiliary_parent] : glm::mat4{1});
            auto auxiliary = pose.local_transforms()[*spring.auxiliary];
            auxiliary.translation +=
                glm::vec3{glm::inverse(auxiliary_world) * glm::vec4{spring.offset * 0.35F, 0}};
            pose.set_local_transform(*spring.auxiliary, auxiliary);
        }
    }
    initialized_ = true;
}

enum class ArmAction { Punch, Guard, Archery };

static void pose_arms(scene::ModelState &pose, ArmAction action, AttackDirection direction,
                      float progress, float release, glm::vec3 aim_direction,
                      std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    bool const shooting = action == ArmAction::Archery;
    float const phase = action == ArmAction::Punch ? progress : 0;
    if (phase <= -1 || phase >= 2)
        return;
    auto const &model = pose.definition();
    // Phase zero is the held guard. Reach full extension at the forward part of the hit sweep.
    bool const hook = direction == AttackDirection::Left || direction == AttackDirection::Right;
    bool const left = direction == AttackDirection::Left;
    float const side = left ? -1.F : 1.F;
    float const peak = direction == AttackDirection::Thrust ? 1.F : hook ? .5F : .32F;
    float weight = progress;
    if (shooting)
        weight =
            release > 0 ? glm::smoothstep(0.F, .6F, release) : glm::smoothstep(0.F, .16F, progress);
    else if (action == ArmAction::Punch)
        weight = glm::smoothstep(-1.F, 0.F, phase) * (1 - glm::smoothstep(1.35F, 2.F, phase));
    float const strike =
        glm::smoothstep(0.F, peak, phase) * (1 - glm::smoothstep(peak, 1.42F, phase));
    auto rotate = [&](std::size_t joint, glm::quat delta) {
        auto local = pose.local_transforms()[joint];
        saved.emplace_back(joint, local);
        auto parent = model.nodes()[joint].parent_index;
        auto basis = parent ? pose.node_rotation(*parent) : glm::quat{1, 0, 0, 0};
        local.rotation =
            glm::normalize(glm::inverse(basis) * glm::slerp(glm::quat{1, 0, 0, 0}, delta, weight) *
                           basis * local.rotation);
        pose.set_local_transform(joint, local);
    };
    if (action != ArmAction::Guard)
        for (auto name : {"spine_02", "Spine1", "Torso", "上半身2"})
            if (auto torso = model.find_node(name)) {
                rotate(*torso,
                       glm::angleAxis(shooting ? -.35F
                                               : side * glm::mix(-.18F, hook ? .58F : .36F, strike),
                                      glm::vec3{0, 1, 0}) *
                           glm::angleAxis(-.12F * strike, glm::vec3{1, 0, 0}));
                break;
            }
    // Aim each segment in character space so imported joint axes need not agree.
    auto aim = [&](std::size_t joint, glm::vec3 bone, glm::vec3 target) {
        if (glm::dot(bone, bone) > 0)
            rotate(joint, glm::rotation(glm::normalize(pose.node_rotation(joint) * bone),
                                        glm::normalize(target)));
    };
    for (bool is_left : {false, true}) {
        float const sign = is_left ? -1.F : 1.F;
        float const reach = is_left == left ? strike : 0.F;
        float const sweep =
            hook ? sign * glm::mix(.85F, -.85F, glm::smoothstep(.1F, .9F, phase)) : 0.F;
        float const lift = direction == AttackDirection::Overhead
                               ? glm::mix(.38F, -.52F, glm::smoothstep(0.F, .85F, phase))
                               : 0.F;
        auto upper = glm::mix(glm::vec3{sign * .24F, -.92F, -.32F},
                              glm::vec3{sweep + (hook ? sign * .46F : 0.F), lift - .1F, -1}, reach);
        auto lower =
            glm::mix(glm::vec3{-sign * .35F, .84F, -.54F},
                     glm::vec3{sweep - sign * (hook ? .96F : .18F), lift + .06F, -1}, reach);
        if (action == ArmAction::Guard) {
            // Keep the grip forward of the face and below the eye line.
            upper = {sign * .32F, -.80F, -.70F};
            lower = {-sign * .20F, .46F, -.91F};
        }
        else if (shooting) {
            auto f = aim_direction;
            auto r = glm::cross(f, glm::vec3{0, 1, 0});
            float pull = release > 0 ? 1.F : glm::smoothstep(.1F, 1.F, progress);
            float nock = 1 - glm::smoothstep(0.F, .24F, progress);
            upper = is_left ? f - .22F * r - glm::vec3{0, .24F, 0}
                            : r * .82F + f * (.75F - 1.5F * pull) - glm::vec3{0, nock * .8F, 0};
            lower = is_left ? f + .26F * r + glm::vec3{0, .34F, 0}
                            : f * (.86F - .61F * pull) - r * (.5F + .4F * pull) +
                                  glm::vec3{0, .33F - nock, 0};
            if (release > 0)
                lower -= f * (1 - release);
        }
        if (auto arm = model.find_node(is_left ? "LeftArm" : "RightArm")) {
            aim(*arm, {0, -1, 0},
                action != ArmAction::Punch
                    ? upper + lower
                    : glm::mix(glm::vec3{-sign * .28F, -.68F, -.72F}, lower, reach));
            continue;
        }
        for (auto names : {is_left ? std::array{"upperarm_l", "lowerarm_l", "hand_l"}
                                   : std::array{"upperarm_r", "lowerarm_r", "hand_r"},
                           is_left ? std::array{"L_Shoulder", "L_Elbow", "L_Hand"}
                                   : std::array{"R_Shoulder", "R_Elbow", "R_Hand"},
                           is_left ? std::array{"左腕", "左ひじ", "左手首"}
                                   : std::array{"右腕", "右ひじ", "右手首"}}) {
            auto shoulder = model.find_node(names[0]), elbow = model.find_node(names[1]),
                 hand = model.find_node(names[2]);
            if (!shoulder || !elbow || !hand)
                continue;
            aim(*shoulder, pose.local_transforms()[*elbow].translation, upper);
            aim(*elbow, pose.local_transforms()[*hand].translation, lower);
            break;
        }
    }
}

void apply_remiel_leg_height(scene::ModelState &pose, float scale, float prone_amount)
{
    auto const waist = pose.definition().find_node("腰");
    auto const lower = pose.definition().find_node("下半身");
    if (!waist || !lower)
        return;
    auto const matrices = pose.model_matrices();
    auto waist_transform = pose.local_transforms()[*waist];
    auto lower_transform = pose.local_transforms()[*lower];
    auto const parent = pose.definition().nodes()[*waist].parent_index;
    auto const parent_matrix = parent ? matrices[*parent] : glm::mat4{1};
    // Stretch the lower body around the feet and translate its waist/upper body by
    // the same extension. Inverse parent converts world-up to the imported rig space.
    auto const extension = matrices[*lower][3].y * (scale - 1) * (1 - prone_amount);
    waist_transform.translation +=
        glm::vec3{glm::inverse(parent_matrix) * glm::vec4{0, extension, 0, 0}};
    lower_transform.scale.y *= scale;
    pose.set_local_transform(*waist, waist_transform);
    pose.set_local_transform(*lower, lower_transform);
}

void apply_punch(scene::ModelState &pose, AttackDirection direction, float phase,
                 std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Punch, direction, phase, 0, {}, saved);
}

void apply_guard(scene::ModelState &pose, float weight,
                 std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Guard, AttackDirection::Thrust, weight, 0, {}, saved);
}

void apply_archery(scene::ModelState &pose, float draw, float release, glm::vec3 aim,
                   std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Archery, AttackDirection::Thrust, draw, release, aim, saved);
}

scene::ModelDefinition::Source make_inventory_model(std::string_view name)
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    auto box = [&](glm::vec3 low, glm::vec3 high, glm::vec3 color,
                   glm::mat4 transform = glm::mat4{1}) {
        std::array<glm::vec3, 8> points;
        for (unsigned i = 0; i < 8; ++i)
            points[i] =
                glm::vec3{transform * glm::vec4{(i & 1) ? high.x : low.x, (i & 2) ? high.y : low.y,
                                                (i & 4) ? high.z : low.z, 1}};
        for (auto const face : std::array{std::array{0U, 2U, 3U, 1U}, std::array{4U, 5U, 7U, 6U},
                                          std::array{0U, 4U, 6U, 2U}, std::array{1U, 3U, 7U, 5U},
                                          std::array{0U, 1U, 5U, 4U}, std::array{2U, 6U, 7U, 3U}}) {
            auto const base = static_cast<std::uint32_t>(vertices.size());
            auto const normal = glm::normalize(
                glm::cross(points[face[1]] - points[face[0]], points[face[2]] - points[face[0]]));
            for (auto const index : face)
                vertices.push_back({.position = points[index],
                                    .normal = normal,
                                    .color = color,
                                    .uv = {0.5F, 0.5F}});
            for (auto index : {0U, 1U, 2U, 0U, 2U, 3U})
                indices.push_back(base + index);
        }
    };
    if (name == "mallet") {
        box({-.024F, -.12F, -.024F}, {.024F, .38F, .024F}, {.34F, .17F, .06F});
        box({-.077F, .26F, -.14F}, {.077F, .40F, .14F}, {.48F, .27F, .10F});
        for (float z : {-.10F, .10F})
            box({-.08F, .255F, z - .012F}, {.08F, .405F, z + .012F}, {.12F, .09F, .06F});
    }
    else if (name.starts_with("construction/")) {
        auto material = name.substr(13);
        auto color = material == "beam"     ? glm::vec3{.20F, .091F, .038F}
                     : material == "board"  ? glm::vec3{.43F, .23F, .094F}
                     : material == "timber" ? glm::vec3{.32F, .146F, .048F}
                     : material == "iron"   ? glm::vec3{.085F, .076F, .064F}
                     : material == "rock"   ? glm::vec3{.24F, .21F, .18F}
                     : material == "canvas" ? glm::vec3{.63F, .46F, .24F}
                     : material == "trim"   ? glm::vec3{.42F, .077F, .034F}
                                            : glm::vec3{.94F, .69F, .23F};
        box(glm::vec3{-.5F}, glm::vec3{.5F}, color);
    }
    else if (name == "iron")
        box({-0.4F, -0.12F, -0.2F}, {0.4F, 0.12F, 0.2F}, {0.32F, 0.36F, 0.4F});
    else if (name == "body-armor") {
        box({-0.28F, -0.38F, -0.12F}, {0.28F, 0.28F, 0.12F}, {0.35F, 0.4F, 0.45F});
        for (float side : {-1.0F, 1.0F}) {
            auto const offset = glm::translate(glm::mat4{1}, glm::vec3{side * 0.29F, 0.22F, 0});
            box({-0.13F, -0.1F, -0.17F}, {0.13F, 0.1F, 0.17F}, {0.45F, 0.5F, 0.55F}, offset);
        }
        box({-0.28F, -0.25F, -0.14F}, {0.28F, -0.19F, 0.14F}, {0.22F, 0.1F, 0.04F});
    }
    else if (name == "boots") {
        for (float x : {-0.16F, 0.16F}) {
            box({x - 0.1F, -0.3F, -0.12F}, {x + 0.1F, 0.3F, 0.12F}, {0.22F, 0.1F, 0.035F});
            box({x - 0.1F, -0.3F, -0.3F}, {x + 0.1F, -0.12F, 0.12F}, {0.28F, 0.14F, 0.05F});
        }
    }
    else if (name == "grain") {
        box({-.16F, -.18F, -.12F}, {.16F, .12F, .12F}, {.57F, .34F, .12F});
        box({-.11F, .12F, -.08F}, {.11F, .18F, .08F}, {.84F, .62F, .26F});
        box({-.12F, .12F, -.09F}, {.12F, .14F, .09F}, {.21F, .09F, .03F});
    }
    else if (name == "meal") {
        box({-.16F, -.07F, -.1F}, {.16F, .07F, .1F}, {.47F, .6F, .23F});
        box({-.02F, -.08F, -.11F}, {.02F, .08F, .11F}, {.85F, .66F, .4F});
    }
    else if (name == "lamb") {
        glm::vec3 const fleece{.88F, .80F, .62F}, face{.21F, .14F, .09F};
        box({-.105F, .105F, -.155F}, {.105F, .285F, .17F}, fleece);
        box({-.084F, .275F, -.13F}, {.084F, .306F, .14F}, fleece);
        box({-.045F, .18F, .165F}, {.045F, .245F, .215F}, fleece);
        box({-.079F, .19F, -.255F}, {.079F, .325F, -.14F}, face);
        box({-.09F, .303F, -.239F}, {.09F, .35F, -.136F}, fleece);
        box({-.05F, .17F, -.277F}, {.05F, .225F, -.252F}, {.40F, .24F, .17F});
        for (float side : {-1.F, 1.F}) {
            float const x = side * .068F;
            for (float z : {-.107F, .119F}) {
                box({x - .019F, 0, z - .02F}, {x + .019F, .13F, z + .02F}, face);
                box({x - .026F, .068F, z - .026F}, {x + .026F, .122F, z + .026F}, fleece);
            }
            box({side * .125F - .05F, .266F, -.204F}, {side * .125F + .05F, .303F, -.154F}, face);
            box({x * .72F - .011F, .255F, -.26F}, {x * .72F + .011F, .279F, -.25F},
                {.01F, .008F, .005F});
        }
    }
    else if (name == "wool") {
        for (int i = -1; i <= 1; ++i) {
            float const x = .11F * i, h = i == 0 ? .115F : .096F;
            box({x - .06F, -h, -.1F}, {x + .06F, h, .1F}, {.87F, .79F, .63F});
        }
        for (float x : {-.078F, .078F})
            box({x - .012F, -.12F, -.105F}, {x + .012F, .12F, .105F}, {.31F, .16F, .07F});
    }
    else if (name == "cloth") {
        for (int i = 0; i < 4; ++i) {
            float const y = .036F * i;
            box({-.18F, y, -.114F}, {.18F, y + .034F, .114F},
                i % 2 ? glm::vec3{.08F, .35F, .42F} : glm::vec3{.05F, .19F, .29F});
            box({.113F, y, -.115F}, {.135F, y + .035F, .115F}, {.94F, .63F, .23F});
        }
    }
    else if (name == "soil")
        box({-0.22F, -0.1F, -0.17F}, {0.22F, 0.1F, 0.17F}, {0.26F, 0.13F, 0.055F});
    else if (name == "shovel") {
        box({-0.024F, -0.22F, -0.024F}, {0.024F, 0.78F, 0.024F}, {0.35F, 0.16F, 0.05F});
        box({-0.1F, -0.24F, -0.025F}, {0.1F, -0.2F, 0.025F}, {0.22F, 0.09F, 0.035F});
        box({-0.13F, 0.72F, -0.015F}, {0.13F, 1.02F, 0.015F}, {0.35F, 0.39F, 0.42F});
        box({-0.09F, 1.02F, -0.015F}, {0.09F, 1.07F, 0.015F}, {0.55F, 0.58F, 0.6F});
    }
    else if (name == "pickaxe") {
        box({-0.025F, -0.15F, -0.025F}, {0.025F, 0.7F, 0.025F}, {0.28F, 0.12F, 0.04F});
        box({-0.04F, 0.55F, -0.35F}, {0.04F, 0.65F, 0.35F}, {0.45F, 0.48F, 0.5F});
    }
    else if (name == "axe") {
        box({-0.025F, -0.15F, -0.025F}, {0.025F, 0.7F, 0.025F}, {0.28F, 0.12F, 0.04F});
        box({-0.06F, 0.51F, -0.055F}, {0.06F, 0.68F, 0.055F}, {0.3F, 0.32F, 0.34F});
        box({-0.035F, 0.46F, -0.24F}, {0.035F, 0.73F, -0.055F}, {0.55F, 0.58F, 0.6F});
    }
    else if (name == "spear") {
        box({-.024F, -.55F, -.024F}, {.024F, 1.48F, .024F}, {.32F, .16F, .06F});
        for (int i = 0; i < 8; ++i) {
            float w = .064F - .007F * i;
            box({-w, 1.45F + .04F * i, -.014F}, {w, 1.49F + .04F * i, .014F}, {.64F, .68F, .71F});
        }
    }
    else if (name == "shield") {
        for (int i = 0; i < 9; ++i) {
            float x = (i - 4) * .092F;
            box({x - .045F, -.53F + std::abs(x) * .63F, -.03F}, {x + .045F, .52F, .03F},
                i % 2 ? glm::vec3{.14F, .21F, .29F} : glm::vec3{.19F, .28F, .37F});
        }
        for (float y : {-.24F, .36F})
            box({-.417F, y, -.045F}, {.417F, y + .05F, .045F}, {.62F, .45F, .19F});
        box({-.085F, -.085F, -.09F}, {.085F, .085F, .04F}, {.7F, .57F, .33F});
    }
    else if (name == "bowstring")
        box({-.004F, -.004F, -1}, {.004F, .004F, 0}, {.88F, .78F, .59F});
    else if (name == "arrow" || name == "broadhead" || name == "bodkin") {
        box({-.012F, -.012F, .06F}, {.012F, .012F, .8F}, {.65F, .38F, .13F});
        float const blade = name == "bodkin" ? .014F : name == "broadhead" ? .055F : .028F;
        box({-blade, -.014F, 0}, {blade, .014F, name == "bodkin" ? .14F : .08F}, {.24F, .27F, .3F});
        box({-.006F, -.045F, .65F}, {.006F, .045F, .78F}, {.92F, .84F, .65F});
        box({-.045F, -.006F, .65F}, {.045F, .006F, .78F}, {.92F, .84F, .65F});
    }
    else if (name == "bow" || name == "longbow" || name == "shortbow" || name == "recurve" ||
             name == "crossbow") {
        bool const crossbow = name == "crossbow";
        if (crossbow) {
            box({-.22F, -.04F, -.042F}, {.55F, .04F, .042F}, {.28F, .13F, .045F});
            box({.12F, -.16F, -.025F}, {.18F, 0, .025F}, {.22F, .09F, .025F});
        }
        auto const base = crossbow
                              ? glm::rotate(glm::mat4{1}, glm::half_pi<float>(), glm::vec3{1, 0, 0})
                              : glm::mat4{1};
        float const scale = name == "longbow" ? 1.55F : name == "shortbow" ? .8F : 1.F;

        for (int i = 0; i < 16; ++i) {
            float const angle = -1.3F + (static_cast<float>(i) + 0.5F) * 2.6F / 16;
            auto transform = glm::translate(
                base, glm::vec3{0.5F * std::cos(angle) +
                                    (name == "recurve"
                                         ? .085F * glm::smoothstep(.85F, 1.3F, std::abs(angle))
                                         : 0),
                                scale * .5F * std::sin(angle), 0});
            transform = glm::rotate(transform, angle, glm::vec3{0, 0, 1});
            box({-0.025F, -0.045F * scale, -0.025F}, {0.025F, 0.045F * scale, 0.025F},
                {0.3F, 0.15F, 0.05F}, transform);
        }
    }
    else
        throw Error("unknown builtin inventory model {}", name);
    return scene::ModelDefinition::Source{std::move(vertices), std::move(indices)};
}

scene::ModelDefinition::Source make_torch_model()
{
    std::array const profile{glm::vec2{0, -0.18F},     glm::vec2{0.025F, -0.18F},
                             glm::vec2{0.035F, 0.32F}, glm::vec2{0.065F, 0.36F},
                             glm::vec2{0.065F, 0.46F}, glm::vec2{0, 0.46F}};
    return revolved_model(profile, {0.25F, 0.12F, 0.045F});
}

scene::ModelDefinition::Source make_flashlight_model()
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    constexpr unsigned sides = 16;
    constexpr float radius = 0.045F;
    constexpr float length = 0.24F;
    for (unsigned i = 0; i < sides; ++i) {
        float const a = glm::two_pi<float>() * static_cast<float>(i) / sides;
        float const b = glm::two_pi<float>() * static_cast<float>(i + 1) / sides;
        glm::vec3 const n0{std::cos(a), std::sin(a), 0};
        glm::vec3 const n1{std::cos(b), std::sin(b), 0};
        auto const base = static_cast<std::uint32_t>(vertices.size());
        for (auto const position :
             std::array{n0 * radius, n1 * radius, n1 * radius + glm::vec3{0, 0, -length},
                        n0 * radius + glm::vec3{0, 0, -length}})
            vertices.push_back({.position = position,
                                .normal = glm::normalize(glm::vec3{position.x, position.y, 0}),
                                .color = {0.12F, 0.14F, 0.16F},
                                .uv = {0.5F, 0.5F}});
        for (auto const index : {0U, 2U, 1U, 0U, 3U, 2U})
            indices.push_back(base + index);
        for (bool front : {false, true}) {
            auto const cap = static_cast<std::uint32_t>(vertices.size());
            glm::vec3 const offset{0, 0, front ? -length : 0};
            glm::vec3 const normal{0, 0, front ? -1 : 1};
            glm::vec3 const color = front ? glm::vec3{0.95F, 0.95F, 0.75F} : glm::vec3{0.12F};
            for (auto const position :
                 std::array{offset, offset + n0 * radius, offset + n1 * radius})
                vertices.push_back(
                    {.position = position, .normal = normal, .color = color, .uv = {0.5F, 0.5F}});
            indices.insert(indices.end(), {cap, cap + (front ? 2U : 1U), cap + (front ? 1U : 2U)});
        }
    }
    return scene::ModelDefinition::Source{std::move(vertices), std::move(indices)};
}

// The placeholder mesh and collision body use the same dimensions.
scene::ModelDefinition::Source make_character_model(CharacterBody const &body)
{
    if (!std::isfinite(body.half_width) || body.half_width <= 0.0F || !std::isfinite(body.height) ||
        body.height <= 0.0F)
        throw Error("character model dimensions must be finite and positive");
    std::vector<scene::Mesh> meshes;
    auto box = [&](float radius, float bottom, float top, glm::vec3 color) {
        std::vector<Vertex> vertices;
        std::vector<std::uint32_t> indices;
        // Separate vertices at hard edges so each box face has its own normal.
        std::array const points{
            glm::vec3{-radius, bottom, -radius}, glm::vec3{radius, bottom, -radius},
            glm::vec3{radius, top, -radius},     glm::vec3{-radius, top, -radius},
            glm::vec3{-radius, bottom, radius},  glm::vec3{radius, bottom, radius},
            glm::vec3{radius, top, radius},      glm::vec3{-radius, top, radius}};
        for (auto const face : std::array{std::array{4U, 5U, 6U, 7U}, std::array{1U, 0U, 3U, 2U},
                                          std::array{0U, 4U, 7U, 3U}, std::array{5U, 1U, 2U, 6U},
                                          std::array{3U, 7U, 6U, 2U}, std::array{0U, 1U, 5U, 4U}}) {
            auto const base = static_cast<std::uint32_t>(vertices.size());
            auto const normal = glm::normalize(
                glm::cross(points[face[1]] - points[face[0]], points[face[2]] - points[face[0]]));
            for (auto const index : face)
                vertices.push_back({.position = points[index],
                                    .normal = normal,
                                    .color = color,
                                    .uv = {0.5F, 0.5F}});
            for (auto const index : {0U, 1U, 2U, 0U, 2U, 3U})
                indices.push_back(base + index);
        }
        meshes.emplace_back(std::move(vertices), std::move(indices));
    };
    float const neck_height = body.height * (2.0F / 3.0F);
    box(body.half_width, 0.0F, neck_height, {0.06F, 0.25F, 0.8F});
    box(body.half_width * (0.22F / 0.3F), 0.0F, body.height - neck_height, {0.95F, 0.65F, 0.15F});
    std::vector<scene::ModelNode> nodes{
        {.name = "Body", .mesh_index = 0},
        {.name = "Head",
         .parent_index = 0,
         .transform = {.translation = {0, neck_height, 0}},
         .mesh_index = 1},
        {.name = "Eyes",
         .parent_index = 1,
         .transform = {.translation = {0, body.eye_height - neck_height, 0}}}};
    auto const turn = glm::angleAxis(glm::radians(10.0F), glm::vec3{0, 1, 0});
    auto const opposite = glm::conjugate(turn);
    glm::quat const rest{1, 0, 0, 0};
    scene::AnimationClip idle{
        .name = "Idle",
        .channels = {{.node = 1,
                      .path = scene::AnimationChannel::Path::Rotation,
                      .times = {0, 1, 2, 3, 4},
                      .values = std::vector<glm::quat>{rest, turn, rest, opposite, rest}}}};
    auto const down = glm::angleAxis(glm::radians(-25.0F), glm::vec3{1, 0, 0});
    scene::AnimationClip nod{
        .name = "Nod",
        .channels = {{.node = 1,
                      .path = scene::AnimationChannel::Path::Rotation,
                      .times = {0.0F, 0.3F, 0.6F, 0.9F, 1.2F, 3.0F},
                      .values = std::vector<glm::quat>{rest, down, rest, down, rest, rest}}}};
    return scene::ModelDefinition::Source{
        std::move(meshes), std::move(nodes), {std::move(idle), std::move(nod)}};
}

} // namespace lc1

namespace lc1 {
glm::mat4 character_reaction_transform(bool dead, float elapsed, CharacterBody const &body)
{
    float const progress =
        glm::clamp(elapsed / (dead ? combat::death_duration : combat::hit_duration), 0.0F, 1.0F);
    float const amount = dead ? progress * progress * (3.0F - 2.0F * progress)
                              : std::sin(progress * glm::pi<float>());
    float const angle = glm::radians(dead ? -90.0F : 12.0F) * amount;
    auto const lift =
        glm::translate(glm::mat4{1}, glm::vec3{0, body.half_width * std::abs(std::sin(angle)), 0});
    return lift * glm::rotate(glm::mat4{1}, angle, glm::vec3{1, 0, 0});
}
} // namespace lc1
