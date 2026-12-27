#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/scene/model-state.hpp"

#include "profile-mesh.hpp"

#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <utility>

namespace lc1 {
RemielMotion::RemielMotion(scene::ModelDefinition const &model)
{
    // Called only for the explicitly selected Remiel asset.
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
    constexpr float breath_seconds = 4;
    time_ = std::fmod(time_ + delta_seconds, breath_seconds);
    if (!dead) {
        if (idle && torso_) {
            auto transform = pose.local_transforms()[*torso_];
            transform.translation.y +=
                0.018F * std::sin(time_ * glm::two_pi<float>() / breath_seconds);
            pose.set_local_transform(*torso_, transform);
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

static void rotate_joint(scene::ModelState &pose, std::size_t joint, glm::quat delta,
                         std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    auto local = pose.local_transforms()[joint];
    saved.emplace_back(joint, local);
    auto const parent = pose.definition().nodes()[joint].parent_index;
    auto const basis = parent ? pose.node_rotation(*parent) : glm::quat{1, 0, 0, 0};
    local.rotation = glm::normalize(glm::inverse(basis) * delta * basis * local.rotation);
    pose.set_local_transform(joint, local);
}

// Model-space targets let the planted foot stay put while the pelvis moves.
struct StepTarget {
    glm::vec3 ankle{};
    glm::quat sole{1, 0, 0, 0};
};

static StepTarget joint_in_pose(scene::ModelDefinition const &rig,
                                std::span<scene::NodeTransform const> locals, std::size_t node)
{
    StepTarget result;
    for (std::optional<std::size_t> i = node; i; i = rig.nodes()[*i].parent_index) {
        auto const &local = locals[*i];
        result.ankle = local.translation + local.rotation * (local.scale * result.ankle);
        result.sole = local.rotation * result.sole;
    }
    return result;
}

static void pose_legs(scene::ModelState &pose, glm::vec2 direction, float stride, float drop,
                      std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved,
                      bool roll_feet, std::array<StepTarget, 2> const *landing)
{
    auto const &rig = pose.definition();
    auto const locals = pose.local_transforms();
    auto const resident = rig.find_node("Hips");
    auto const pelvis = resident ? resident : rig.find_node("pelvis");
    if (!pelvis)
        return;
    // Face along a forward diagonal, and back into a rear diagonal. Keep the turn
    // continuous through a strafe, where the feet take most of the lateral motion.
    constexpr float diagonal = glm::quarter_pi<float>();
    float const angle = std::clamp(
        std::atan2(direction.x, std::max(glm::one_over_root_two<float>(), std::abs(direction.y))),
        -diagonal, diagonal);
    float const yaw = angle * (2 * glm::smoothstep(-.45F, .7F, direction.y) - 1);
    constexpr glm::vec3 up{0, 1, 0};
    auto const turn = glm::angleAxis(yaw, up);
    // Solve in the frame of the turned pelvis. On forward diagonals the original
    // clip already has the correct stride, knee bend and toe roll.
    auto const travel = glm::inverse(turn) * glm::vec3{direction.x, 0, direction.y};
    float const weight = stride > 0 ? glm::smoothstep(.001F, .65F, 1.F + travel.z) : 0;
    float const lateral = std::abs(travel.x);
    if (drop > 0 || weight > 0 || landing) {
        float phase = 0;
        if (auto const playback = pose.playback(); weight > 0 && playback) {
            auto const duration = rig.animations()[playback->animation].duration();
            if (duration > 0)
                phase = static_cast<float>(playback->time) / duration;
            // Resident Walk starts on the right foot, the shared GLB rig on the left.
            if (resident)
                phase += .5F;
        }

        struct Leg {
            std::size_t hip, knee, ankle;
            glm::vec3 upper, lower, target;
            glm::quat sole;
            float a, b, side;
        };

        std::array<Leg, 2> legs;
        std::size_t count = 0;
        for (bool left : {true, false}) {
            auto const hip = rig.find_node(left ? "thigh_l" : "thigh_r");
            auto const knee = rig.find_node(left ? "calf_l" : "calf_r");
            auto const ankle = rig.find_node(left ? "foot_l" : "foot_r");
            if (!hip || !knee || !ankle)
                continue;
            auto const upper = pose.node_rotation(*hip) * locals[*knee].translation;
            auto const lower = pose.node_rotation(*knee) * locals[*ankle].translation;
            float const a = glm::length(upper), b = glm::length(lower);
            if (a == 0 || b == 0)
                continue;
            float const side = left ? -1.F : 1.F;
            auto target = upper + lower;
            auto sole = pose.node_rotation(*ankle);
            if (landing) {
                auto const &step = (*landing)[left ? 0 : 1];
                target = step.ankle - joint_in_pose(rig, locals, *hip).ankle;
                sole = step.sole;
                auto const vertical = std::sqrt(
                    std::max(0.F, (a + b) * (a + b) - target.x * target.x - target.z * target.z));
                drop = std::max(drop, -target.y - vertical);
            }
            else if (weight > 0) {
                // Use the rig's neutral sole height and orientation, but the animated hip.
                glm::vec3 rest{};
                glm::quat flat{1, 0, 0, 0};
                for (auto i = ankle; i; i = rig.nodes()[*i].parent_index) {
                    auto const &bind = rig.nodes()[*i].transform;
                    rest = bind.translation + bind.rotation * (bind.scale * rest);
                    flat = bind.rotation * flat;
                }
                auto const origin = joint_in_pose(rig, locals, *hip).ankle;
                // During contact, the foot travels back exactly as far as the body advances.
                // Shorten contact at speed and return the foot through a low arc.
                float const reach = (a + b) * std::lerp(.29F, .17F, lateral);
                float const contact = std::min(.5F, 2 * reach / stride);
                float const t = glm::fract(phase + (left ? 0.F : .5F));
                float const swing = std::max(0.F, (t - contact) / (1 - contact));
                float const half_step = stride * contact * .5F;
                float const offset = t <= contact
                                         ? half_step - stride * t
                                         : half_step * (2 * glm::smoothstep(0.F, 1.F, swing) - 1);
                float const u = t <= contact ? t / contact : swing;
                float const arc = std::sin(glm::pi<float>() * u);
                // With a short lateral reach both ankles can be in the return
                // arc at once. Put the weight on the toe pad until the other
                // foot lands, then lift through the middle half of the cycle.
                float const swing_height =
                    roll_feet
                        ? std::sin(glm::pi<float>() * glm::clamp(2 * t - .5F - contact, 0.F, 1.F))
                        : (t <= contact ? 0.F : arc);
                float const lift = swing_height * swing_height;
                // At footfall the other foot is half a cycle ahead. Allow just enough
                // lateral travel to close the step without crossing the feet.
                float const closing = glm::smoothstep(0.F, 1.F - contact, .5F);
                float const width = (a + b) * .08F + closing * lateral * half_step;
                auto const center = glm::vec3{side * width, rest.y, rest.z} - origin;
                auto step = center + travel * offset;
                step.y += std::min(.135F, .085F * stride) * lift * lift;
                if (roll_feet) {
                    if (auto const ball = rig.find_node(left ? "ball_l" : "ball_r")) {
                        // Backsteps land on the forefoot. Side steps lift the
                        // heel just before release. Keep the toe pad planted.
                        auto const reverse = glm::clamp(travel.z, 0.F, 1.F);
                        auto const rise = t <= contact ? glm::smoothstep(.64F, 1.F, u)
                                                       : 1.F - glm::smoothstep(0.F, .32F, u);
                        auto const land = t <= contact ? 1.F - glm::smoothstep(0.F, .36F, u)
                                                       : glm::smoothstep(.68F, 1.F, u);
                        auto const tilt = glm::angleAxis(-.27F * std::lerp(rise, land, reverse),
                                                         glm::vec3{1, 0, 0});
                        auto const &bind = rig.nodes()[*ball].transform;
                        auto const pivot = flat * bind.translation;
                        step += pivot - tilt * pivot;
                        auto toe = locals[*ball];
                        saved.emplace_back(*ball, toe);
                        toe.rotation = glm::slerp(
                            toe.rotation,
                            glm::inverse(flat) * glm::inverse(tilt) * flat * bind.rotation, weight);
                        pose.set_local_transform(*ball, toe);
                        flat = tilt * flat;
                    }
                }
                target = glm::mix(target, step, weight);
                sole = glm::slerp(sole, flat, weight);

                // Reserve reach for both ends of stance. Ease the pelvis up between
                // contacts instead of following the abrupt reversal of the planted foot.
                auto const extent = travel * (half_step * (1.F - .35F * arc * arc));
                auto const far = center + (glm::dot(center, extent) > 0 ? extent : -extent);
                float const length = (a + b) * .996F; // Leave about 10 degrees of knee flexion.
                float const vertical =
                    std::sqrt(std::max(0.F, length * length - far.x * far.x - far.z * far.z));
                drop = std::max(drop, weight * (-center.y - vertical));
            }
            legs[count++] = {*hip, *knee, *ankle, upper, lower, target, sole, a, b, side};
        }
        if (drop > 0) {
            auto local = locals[*pelvis];
            saved.emplace_back(*pelvis, local);
            auto const parent = rig.nodes()[*pelvis].parent_index;
            auto const basis =
                parent ? glm::inverse(pose.node_rotation(*parent)) : glm::quat{1, 0, 0, 0};
            local.translation -= basis * (drop * up);
            pose.set_local_transform(*pelvis, local);
        }
        for (std::size_t i = 0; i < count; ++i) {
            auto [hip, knee, ankle, upper, lower, target, sole, a, b, side] = legs[i];
            target.y += drop;
            float const c = glm::length(target);
            if (c == 0)
                continue;
            auto const axis = target / c;
            // The knee bends toward the front of the body even when backing up.
            glm::vec3 const pole{side * .25F * lateral, 0, -1};
            auto bend = glm::normalize(pole - glm::dot(pole, axis) * axis);
            // Keep the sampled knee plane as the stride leaves the forward clip.
            auto sampled = upper - glm::dot(upper, axis) * axis;
            if (landing) {
                auto const old = glm::normalize(upper + lower);
                sampled = glm::rotation(old, axis) * (upper - glm::dot(upper, old) * old);
            }
            if (weight < 1 && glm::dot(sampled, sampled) > 1e-8F)
                bend = glm::normalize(glm::mix(glm::normalize(sampled), bend, weight));
            float const along = (a * a + c * c - b * b) / (2 * c);
            auto const thigh =
                along * axis + std::sqrt(std::max(0.F, a * a - along * along)) * bend;
            auto const swing = glm::rotation(upper / a, glm::normalize(thigh));
            rotate_joint(pose, hip, swing, saved);
            auto const flex = glm::rotation(swing * (lower / b), glm::normalize(target - thigh));
            rotate_joint(pose, knee, flex, saved);
            rotate_joint(pose, ankle, sole * glm::inverse(pose.node_rotation(ankle)), saved);
        }
    }
    if (yaw != 0) {
        // The chest follows two thirds of the turn. Counter-rotate at the neck
        // so the eyes retain the sampled look direction.
        rotate_joint(pose, *pelvis, turn, saved);
        if (auto spine = rig.find_node(resident ? "Torso" : "spine_01"))
            rotate_joint(pose, *spine, glm::angleAxis(-yaw / 3, up), saved);
        if (auto neck = rig.find_node(resident ? "Head" : "neck_01"))
            rotate_joint(pose, *neck, glm::angleAxis(-2 * yaw / 3, up), saved);
    }
}

void apply_gait_pose(scene::ModelState &pose, glm::vec2 direction, float stride, float drop,
                     std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved,
                     bool roll_feet)
{
    pose_legs(pose, direction, stride, drop, saved, roll_feet, nullptr);
}

std::optional<GaitStop> plan_gait_stop(scene::ModelState const &pose, glm::vec2 direction)
{
    auto const &rig = pose.definition();
    auto const left = rig.find_node("foot_l");
    auto const right = rig.find_node("foot_r");
    if (!left || !right || direction == glm::vec2{})
        return std::nullopt;
    auto const l = joint_in_pose(rig, pose.local_transforms(), *left).ankle;
    auto const r = joint_in_pose(rig, pose.local_transforms(), *right).ankle;
    auto const forward = glm::normalize(direction);
    bool const left_leads = glm::dot(glm::vec2{l.x - r.x, l.z - r.z}, forward) > 0;
    auto const lead = left_leads ? l : r;
    return GaitStop{left_leads, {lead.x, lead.z}, forward};
}

void blend_gait(scene::ModelState &pose, std::span<scene::NodeTransform const> previous,
                float progress, std::optional<glm::vec2> travel,
                std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved,
                std::optional<GaitStop> stop)
{
    auto const &rig = pose.definition();
    auto const target = pose.local_transforms();
    std::array<StepTarget, 2> landing;
    constexpr float mid_stance = .56F;
    std::optional<glm::vec3> support;
    std::array<float, 2> weight{};
    std::array<std::optional<std::size_t>, 2> toes{};
    float const t = glm::smoothstep(0.F, 1.F, progress);
    auto const left = travel ? rig.find_node("foot_l") : std::nullopt;
    auto const right = travel ? rig.find_node("foot_r") : std::nullopt;
    if (left && right) {
        toes = {rig.find_node("ball_l"), rig.find_node("ball_r")};
        std::array const from{joint_in_pose(rig, previous, *left),
                              joint_in_pose(rig, previous, *right)};
        // A raised lead foot must finish landing before the trailing foot
        // leaves support. Grounded feet only need a brief weight transfer.
        std::size_t const lead = stop && !stop->left ? 1 : 0;
        std::array goal{joint_in_pose(rig, target, *left), joint_in_pose(rig, target, *right)};
        float transfer = 0;
        if (stop) {
            auto &front = goal[lead].ankle;
            float const clearance = from[lead].ankle.y - front.y;
            transfer = std::lerp(.015F, .34F, glm::smoothstep(0.F, front.y, clearance));
            auto const ahead = glm::dot(stop->ankle - glm::vec2{front.x, front.z}, stop->direction);
            if (ahead > 0) {
                front.x = stop->ankle.x;
                front.z = stop->ankle.y;
                // The trailing leg closes part of the gap without passing the lead foot.
                auto const stride = ahead * glm::vec3{stop->direction.x, 0, stop->direction.y};
                goal[1 - lead].ankle += .22F * stride;
            }
            // Use the foot geometry for both single and double support.
            // Approximate each sole centre a third of the way to the ball.
            std::array centers{goal[0].ankle, goal[1].ankle};
            for (std::size_t i = 0; i < 2; ++i) {
                if (toes[i])
                    centers[i] += goal[i].sole * rig.nodes()[*toes[i]].transform.translation / 3.F;
            }
            // Carry the weight from the lead heel onto the sole, then
            // share it between the feet as the closing step lands.
            auto const loaded =
                glm::mix(front, centers[lead], glm::smoothstep(transfer, mid_stance, progress));
            support = glm::mix(loaded, (centers[0] + centers[1]) * .5F,
                               glm::smoothstep(mid_stance, 1.F, progress));
        }
        for (std::size_t i = 0; i < 2; ++i) {
            auto const &to = goal[i];
            float u = t;
            if (stop)
                u = i == lead ? glm::smoothstep(0.F, transfer, progress)
                              : glm::smoothstep(transfer, .78F, progress);
            weight[i] = u;
            auto &step = landing[i];
            // At start-up, express the previous contact in the moving frame.
            auto const anchor = from[i].ankle - glm::vec3{travel->x, 0, travel->y};
            step.ankle = glm::mix(anchor, to.ankle, u);
            step.sole = glm::slerp(from[i].sole, to.sole, u);
            if (toes[i]) {
                // The ball sweeps an arc when the heel rises. Keep it above
                // the line between its two contact heights during the blend.
                auto const pivot = rig.nodes()[*toes[i]].transform.translation;
                auto const height = std::lerp((from[i].sole * pivot).y, (to.sole * pivot).y, u);
                step.ankle.y += std::max(0.F, height - (step.sole * pivot).y);
            }
            if (!stop && *travel != glm::vec2{}) {
                // On restart the clip may still put the trailing leg behind
                // its last footprint. Hold that footprint until it catches up.
                glm::vec3 const axis = glm::normalize(glm::vec3{travel->x, 0, travel->y});
                step.ankle -= std::min(0.F, glm::dot(step.ankle - anchor, axis)) * axis;
            }
            if (stop && i != lead) {
                float const lift =
                    std::min(.65F * to.ankle.y, .22F * glm::distance(anchor, to.ankle));
                // The trailing heel is often already raised. Let the foot
                // clear the ground as the hips pass over the support leg.
                step.ankle.y += lift * 4.F * u * (1.F - u) * (.35F + u);
            }
        }
    }
    // Keep the new clip advancing and restore sparse channels before the next sample.
    if (progress < 1) {
        for (std::size_t j = 0; j < target.size(); ++j) {
            auto const &a = previous[j];
            auto const &b = target[j];
            float const u = toes[0] == j ? weight[0] : toes[1] == j ? weight[1] : t;
            saved.emplace_back(j, b);
            pose.set_local_transform(
                j, {.translation = glm::mix(a.translation, b.translation, u),
                    .rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, u)),
                    .scale = glm::mix(a.scale, b.scale, u)});
        }
    }
    if (support) {
        if (auto const pelvis = rig.find_node("pelvis")) {
            auto const start = joint_in_pose(rig, previous, *pelvis).ankle;
            auto const current = joint_in_pose(rig, target, *pelvis).ankle;
            float const u = std::min(1.F, progress / mid_stance);
            // A cubic ease-out carries the incoming motion up to mid-stance.
            float const brake = u + u * (1 - u) * (.45F + .55F * u);
            auto shift = glm::mix(start, *support, brake) - current;
            shift.y = 0;
            auto local = target[*pelvis];
            saved.emplace_back(*pelvis, local);
            auto const parent = rig.nodes()[*pelvis].parent_index;
            local.translation += parent ? glm::inverse(pose.node_rotation(*parent)) * shift : shift;
            pose.set_local_transform(*pelvis, local);
        }
    }
    if (left && right)
        pose_legs(pose, {0, -1}, 0, 0, saved, false, &landing);
}

enum class ArmAction { Punch, Sword, Guard, Archery };

static void pose_arms(scene::ModelState &pose, ArmAction action, AttackDirection direction,
                      float progress, float release, glm::vec3 aim_direction,
                      std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    bool const shooting = action == ArmAction::Archery;
    bool const sword = action == ArmAction::Sword;
    float const phase = action == ArmAction::Punch || sword ? progress : 0;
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
    else if (sword)
        weight = glm::smoothstep(0.F, 1.F, std::min(phase + 1, 2 - phase));
    float const strike =
        glm::smoothstep(0.F, peak, phase) * (1 - glm::smoothstep(peak, 1.42F, phase));
    auto rotate = [&](std::size_t joint, glm::quat delta) {
        rotate_joint(pose, joint, glm::slerp(glm::quat{1, 0, 0, 0}, delta, weight), saved);
    };
    // The sword clip supplies the body turn and the off-hand counterbalance.
    if (action != ArmAction::Guard && !sword)
        for (auto name : {"spine_02", "Torso", "上半身2"})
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
        if (sword && is_left)
            continue;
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
        if (sword) {
            auto const t = glm::smoothstep(0.F, 1.F, phase);
            if (hook) {
                // Lead the horizontal cut with the elbow, keeping the hilt ahead of the chest.
                float const across = side * (1 - 2 * t);
                upper = {.26F + .75F * across, -.56F, -.86F};
                lower = {-.34F + 1.16F * across, -.12F, -1.F};
            }
            else {
                // Chamber the grip below the ribs and drive it straight forward.
                upper = glm::mix(glm::vec3{.31F, -.96F, .14F}, glm::vec3{.1F, -.28F, -1.F}, t);
                lower = glm::mix(glm::vec3{-.39F, .17F, -1.F}, glm::vec3{-.22F, -.16F, -1.F}, t);
            }
        }
        else if (action == ArmAction::Guard) {
            // Keep the grip forward of the face and below the eye line.
            upper = {sign * .32F + .28F * aim_direction.x, -.80F, -.70F};
            lower = {-sign * .20F + .46F * aim_direction.x, .25F + .21F * aim_direction.y, -.91F};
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

void apply_sword_strike(scene::ModelState &pose, AttackDirection direction, float phase,
                        std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Sword, direction, phase, 0, {}, saved);
}

void apply_guard(scene::ModelState &pose, glm::vec2 axis, float weight,
                 std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Guard, AttackDirection::Thrust, weight, 0, {axis, 0}, saved);
}

void apply_archery(scene::ModelState &pose, float draw, float release, glm::vec3 aim,
                   std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved)
{
    pose_arms(pose, ArmAction::Archery, AttackDirection::Thrust, draw, release, aim, saved);
}

static scene::ModelDefinition::Source make_firewood()
{
    ProfileMesh log;
    log.loft({},
             {{-1, .92F, .91F},
              {-.965F, 1, .99F},
              {-.24F, .982F, .95F, .03F},
              {.6F, .99F, 1, -.017F},
              {.97F, 1, .96F},
              {1, .954F, .918F}},
             {.16F, .072F, .031F}, 18);
    // One atlas for all cylinders. Reserve the bottom quarter for end grain.
    for (auto &vertex : log.vertices) {
        if (std::abs(vertex.normal.y) > .99F)
            vertex.uv = glm::vec2{.5F, .875F} + (vertex.uv - .5F) * glm::vec2{.47F, .235F};
        else
            vertex.uv.y = .01F + .73F * vertex.uv.y;
    }

    // Bake elongated Voronoi cells into the bark. The seams glow most strongly
    // near the middle of the log, where the surrounding wood is darkest.
    constexpr int width = 192, height = 384, bark = height * 3 / 4;
    std::minstd_rand rng{413};
    auto const random = [&] { return static_cast<float>(rng() % 1024) / 1024.F; };
    constexpr int columns = 15, rows = 11;
    glm::vec2 seeds[rows][columns];
    for (auto &row : seeds)
        for (auto &point : row)
            point = .12F + .76F * glm::vec2{random(), random()};
    scene::EmbeddedImage albedo{{width, height}, {}}, embers{{width, height}, {}};
    albedo.rgba.reserve(width * height * 4);
    embers.rgba.reserve(width * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float const grit = random();
            float shade, glow = 0;
            if (y < bark) {
                float const u = (x + .5F) / width, v = (y + .5F) / bark;
                float const grain = std::sin(u * glm::two_pi<float>() * 54 + v * 5);
                glm::vec2 const p{u * columns + .13F * std::sin(19 * v) + .037F * grain,
                                  v * rows + .074F * grit};
                int const col = static_cast<int>(std::floor(p.x)), row = static_cast<int>(p.y);
                float first = 4, second = 4;
                for (int j = row - 1; j <= row + 1; ++j)
                    for (int i = col - 1; i <= col + 1; ++i) {
                        auto const offset =
                            seeds[(j + rows) % rows][(i + columns) % columns] + glm::vec2{i, j} - p;
                        float const d = glm::dot(offset, offset);
                        second = std::min(second, std::max(first, d));
                        first = std::min(first, d);
                    }
                float const crack = 1 - glm::smoothstep(.01F, .11F + .06F * grit,
                                                        std::sqrt(second) - std::sqrt(first));
                float const heat = 1 - glm::smoothstep(.12F, .49F, std::abs(v - .5F));
                shade = (181 + 29 * grain + 42 * grit - 87 * heat) * (1 - .76F * crack);
                glow = (177 + 76 * grit) * heat * crack;
            }
            else {
                float const radius = glm::length(glm::vec2{x - width / 2.F, y - .875F * height});
                shade = 157 + 38 * grit + 32 * std::sin(radius * 1.63F + grit);
            }
            auto const base = static_cast<std::uint8_t>(shade);
            auto const emission = static_cast<std::uint8_t>(glow);
            albedo.rgba.insert(albedo.rgba.end(), {base, base, base, 255});
            embers.rgba.insert(embers.rgba.end(), {emission, emission, emission, 255});
        }
    }
    scene::EmbeddedMaterials materials;
    materials.images.push_back(std::move(albedo));
    materials.images.push_back(std::move(embers));
    materials.materials.push_back({.parameters = {.emissive_factor = {3.1F, .24F, .01F},
                                                  .metallic_factor = 0,
                                                  .roughness_factor = .89F},
                                   .base_color = 0,
                                   .metallic_roughness = std::nullopt,
                                   .normal = std::nullopt,
                                   .emissive = 1});
    materials.mesh_materials.push_back(0);
    std::vector<scene::Mesh> meshes;
    meshes.emplace_back(std::move(log.vertices), std::move(log.indices));
    return {
        std::move(meshes), {{.name = "Firewood", .mesh_index = 0}}, {}, {}, std::move(materials)};
}

scene::ModelDefinition::Source make_inventory_model(std::string_view name)
{
    using V = glm::vec3;
    using Ring = ProfileMesh::Ring;
    constexpr V wood{.30F, .133F, .047F}, steel{.31F, .35F, .39F}, leather{.115F, .047F, .019F},
        brass{.65F, .395F, .13F}, edge{.67F, .73F, .77F};
    auto const along_z = glm::angleAxis(glm::half_pi<float>(), V{1, 0, 0});
    ProfileMesh mesh;
    auto &[vertices, indices] = mesh;
    auto box = [&](glm::vec3 low, glm::vec3 high, glm::vec3 color) {
        std::array<glm::vec3, 8> points;
        for (unsigned i = 0; i < 8; ++i)
            points[i] = glm::vec3{(i & 1) ? high.x : low.x, (i & 2) ? high.y : low.y,
                                  (i & 4) ? high.z : low.z};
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
        mesh.rod({0, -.12F, 0}, {0, .38F, 0}, .022F, wood);
        mesh.loft({0, .33F, 0},
                  {{-.14F, .067F, .067F},
                   {-.12F, .078F, .078F},
                   {.12F, .078F, .078F},
                   {.14F, .067F, .067F}},
                  wood * 1.5F, 10, along_z);
        for (float z : {-.1F, .1F})
            mesh.loft({0, .33F, z}, {{-.012F, .082F, .082F}, {.012F, .082F, .082F}}, steel * .48F,
                      10, along_z);
    }
    else if (name == "construction/firewood")
        return make_firewood();
    else if (name == "construction/rock") {
        mesh.loft({},
                  {{-.5F, .21F, .22F},
                   {-.26F, .47F, .48F, -.03F, .08F},
                   {.1F, .51F, .48F},
                   {.38F, .41F, .42F, .05F, -.04F},
                   {.5F, .21F, .18F, .03F, -.08F}},
                  {.13F, .118F, .108F}, 9);
        for (auto &vertex : vertices) {
            auto const p = vertex.position;
            float const grain = std::sin(21 * p.x + 17 * p.z + 9 * p.y);
            vertex.position *= 1 + .073F * grain;
            vertex.color *= .86F + .32F * grain;
        }
    }
    else if (name.starts_with("construction/")) {
        auto material = name.substr(13);
        auto color = material == "beam"     ? glm::vec3{.20F, .091F, .038F}
                     : material == "board"  ? glm::vec3{.43F, .23F, .094F}
                     : material == "timber" ? glm::vec3{.32F, .146F, .048F}
                     : material == "iron"   ? glm::vec3{.085F, .076F, .064F}
                     : material == "canvas" ? glm::vec3{.63F, .46F, .24F}
                     : material == "trim"   ? glm::vec3{.42F, .077F, .034F}
                                            : glm::vec3{.94F, .69F, .23F};
        box(glm::vec3{-.5F}, glm::vec3{.5F}, color);
    }
    else if (name == "iron")
        box({-0.4F, -0.12F, -0.2F}, {0.4F, 0.12F, 0.2F}, {0.32F, 0.36F, 0.4F});
    else if (name == "body-armor") {
        // Form the breastplate over the ribs, with overlapping lames below the belt.
        mesh.loft({},
                  {{-.23F, .2F, .135F},
                   {-.12F, .213F, .14F},
                   {.039F, .269F, .174F, -.024F},
                   {.128F, .25F, .16F, -.023F},
                   {.219F, .224F, .127F},
                   {.26F, .123F, .109F}},
                  steel, 24);
        mesh.loft({}, {{.221F, .181F, .145F}, {.266F, .125F, .12F}, {.302F, .12F, .115F}}, edge,
                  20);
        mesh.loft({}, {{.299F, .109F, .104F}, {.303F, .109F, .104F}}, leather, 20);
        mesh.loft({}, {{-.226F, .229F, .155F}, {-.166F, .228F, .156F}}, leather, 20);
        box({-.048F, -.222F, -.169F}, {.048F, -.17F, -.151F}, brass);
        for (int i = 0; i < 3; ++i) {
            float const y = -.264F - i * .055F;
            float const w = .251F + i * .014F;
            mesh.loft({0, y, 0},
                      {{-.012F, w, .178F}, {0, w + .002F, .18F}, {.064F, w - .036F, .148F}},
                      i % 2 ? steel : steel * .78F, 20);
            for (float side : {-1.F, 1.F}) {
                float const x = side * (.279F + i * .028F);
                V const shoulder{x, .182F - i * .069F, 0};
                mesh.loft(shoulder,
                          {{0, .129F, .165F},
                           {.047F, .122F, .154F},
                           {.115F, .077F, .108F},
                           {.13F, .032F, .048F}},
                          i % 2 ? steel : steel * 1.17F, 16);
                mesh.loft(shoulder, {{0, .133F, .169F}, {.014F, .131F, .168F}}, brass, 16);
                mesh.oval(shoulder + V{0, .028F, -.16F}, V{.009F}, brass);
            }
        }
    }
    else if (name == "boots") {
        for (float x : {-.14F, .14F})
            leather_boot(mesh, {x, -.3F, 0}, 1.3F);
    }
    else if (name == "grain") {
        mesh.loft({},
                  {{-.18F, .118F, .096F},
                   {-.152F, .155F, .113F},
                   {-.063F, .16F, .126F},
                   {.049F, .13F, .11F, 0, 0, .005F},
                   {.108F, .055F, .05F},
                   {.158F, .088F, .076F, .016F, 0, .009F},
                   {.17F, .056F, .058F, .019F, 0, .009F}},
                  {.64F, .391F, .16F}, 32);
        mesh.loft({}, {{.095F, .074F, .067F}, {.11F, .071F, .063F}, {.123F, .073F, .069F}},
                  leather);
        for (float x : {-.04F, .04F})
            mesh.rod({0, .106F, -.064F}, {x, .02F, -.125F}, .007F, wood);
    }
    else if (name == "meal") {
        mesh.loft({},
                  {{-.065F, .118F, .087F},
                   {-.035F, .16F, .105F},
                   {.018F, .158F, .107F},
                   {.062F, .111F, .084F}},
                  {.245F, .38F, .097F});
        mesh.loft({},
                  {{-.068F, .024F, .09F},
                   {-.035F, .024F, .113F},
                   {.018F, .024F, .115F},
                   {.066F, .024F, .089F}},
                  {.85F, .66F, .4F});
        mesh.oval({0, .073F, 0}, {.035F, .018F, .025F}, wood);
    }
    else if (name == "lamb") {
        constexpr V fleece{.88F, .8F, .62F}, face{.19F, .123F, .074F}, black{.015F, .009F, .006F};
        mesh.oval({0, .209F, .009F}, {.108F, .103F, .18F}, fleece);
        mesh.oval({0, .212F, .178F}, {.029F, .045F, .038F}, fleece);
        mesh.loft({},
                  {{.193F, .033F, .042F, -.241F},
                   {.226F, .052F, .061F, -.224F},
                   {.274F, .071F, .065F, -.2F},
                   {.324F, .061F, .061F, -.184F}},
                  face);
        mesh.oval({0, .306F, -.17F}, {.078F, .055F, .106F}, fleece);
        mesh.oval({0, .211F, -.28F}, {.028F, .017F, .012F}, black);
        for (float side : {-1.F, 1.F}) {
            for (float z : {-.098F, .116F}) {
                V const foot{side * .061F, 0, z};
                mesh.loft(foot,
                          {{.018F, .013F, .014F}, {.085F, .016F, .017F}, {.164F, .023F, .026F}},
                          face, 8);
                mesh.loft(foot, {{0, .02F, .027F, -.006F}, {.026F, .014F, .017F}}, black, 8);
                mesh.oval(foot + V{0, .141F, 0}, {.036F, .06F, .046F}, fleece);
            }
            mesh.oval({side * .105F, .281F, -.183F}, {.06F, .019F, .028F}, face,
                      glm::angleAxis(-side * .33F, V{0, 0, 1}));
            mesh.oval({side * .047F, .268F, -.247F}, V{.012F}, black);
            for (int i = 0; i < 4; ++i)
                mesh.oval({side * .052F, .262F, -.085F + .061F * i}, {.046F, .045F, .052F}, fleece);
        }
    }
    else if (name == "wool") {
        constexpr V wool{.87F, .79F, .63F};
        auto const across = glm::angleAxis(-glm::half_pi<float>(), V{0, 0, 1});
        mesh.loft({},
                  {{-.17F, .069F, .074F},
                   {-.147F, .096F, .1F},
                   {-.08F, .083F, .086F},
                   {0, .118F, .109F},
                   {.08F, .083F, .086F},
                   {.147F, .096F, .1F},
                   {.17F, .069F, .074F}},
                  wool, 16, across);
        for (float x : {-.08F, .08F})
            mesh.loft({x, 0, 0}, {{-.011F, .094F, .097F}, {.011F, .094F, .097F}}, wood, 16, across);
    }
    else if (name == "cloth") {
        for (int i = 0; i < 4; ++i) {
            float const y = .036F * i, x = (i % 2) * .01F;
            auto const fabric = i % 2 ? V{.08F, .35F, .42F} : V{.05F, .19F, .29F};
            box({x - .16F, y, -.114F}, {x + .16F, y + .035F, .114F}, fabric);
            for (float end : {x - .16F, x + .16F})
                mesh.rod({end, y + .017F, -.114F}, {end, y + .017F, .114F}, .017F, fabric);
            for (float stripe : {x + .103F, x + .122F})
                box({stripe, y, -.115F}, {stripe + .009F, y + .036F, .115F}, brass);
        }
    }
    else if (name == "soil") {
        mesh.loft({},
                  {{-.094F, .186F, .15F},
                   {-.032F, .211F, .169F},
                   {.041F, .16F, .113F, 0, -.028F},
                   {.098F, .068F, .057F, .017F, -.051F}},
                  {.26F, .13F, .055F}, 9);
        for (float side : {-1.F, 1.F})
            mesh.oval({.099F, .023F, side * .063F}, {.058F, .042F, .049F}, {.33F, .19F, .104F});
    }
    else if (name == "shovel") {
        mesh.rod({0, -.098F, 0}, {0, .74F, 0}, .019F, wood);
        for (float x : {-.082F, .082F})
            mesh.rod({0, -.082F, 0}, {x, -.22F, 0}, .012F, steel);
        mesh.rod({-.098F, -.22F, 0}, {.098F, -.22F, 0}, .021F, leather);
        mesh.loft({},
                  {{.72F, .106F, .008F},
                   {.74F, .13F, .01F},
                   {.93F, .125F, .009F, -.018F},
                   {1.012F, .095F, .006F, -.022F}},
                  steel);
        mesh.loft({},
                  {{1.012F, .095F, .006F, -.022F},
                   {1.05F, .046F, .003F, -.024F},
                   {1.07F, .005F, .001F, -.025F}},
                  edge);
        mesh.loft({}, {{.616F, .023F, .023F}, {.728F, .027F, .026F}, {.87F, .008F, .004F, -.019F}},
                  steel * .58F);
        mesh.rod({0, .66F, -.024F}, {0, .66F, .024F}, .006F, brass);
    }
    else if (name == "pickaxe" || name == "axe") {
        mesh.loft({},
                  {{-.15F, .021F, .026F, .009F},
                   {-.125F, .023F, .028F, .007F},
                   {0, .018F, .021F},
                   {.36F, .016F, .021F, -.017F},
                   {.56F, .022F, .028F},
                   {.689F, .023F, .031F}},
                  wood);
        mesh.loft({},
                  {{.515F, .023F, .03F},
                   {.55F, .036F, .045F},
                   {.66F, .038F, .049F},
                   {.679F, .032F, .043F}},
                  steel * .53F);
        V const eye{0, .61F, 0};
        if (name == "pickaxe") {
            mesh.loft(eye,
                      {{-.35F, .002F, .002F, .068F},
                       {-.242F, .014F, .016F, .026F},
                       {-.11F, .021F, .025F},
                       {0, .033F, .042F, -.009F},
                       {.14F, .02F, .021F},
                       {.29F, .038F, .012F, .041F},
                       {.35F, .05F, .002F, .072F}},
                      steel, 8, along_z);
        }
        else {
            mesh.loft(eye,
                      {{-.207F, .012F, .113F, .017F},
                       {-.135F, .02F, .072F, -.012F},
                       {-.073F, .022F, .052F, -.013F},
                       {0, .037F, .064F},
                       {.07F, .031F, .052F}},
                      steel, 12, along_z);
            mesh.loft(eye,
                      {{-.24F, .001F, .039F},
                       {-.233F, .003F, .099F, .01F},
                       {-.218F, .008F, .128F, .018F},
                       {-.207F, .012F, .113F, .017F}},
                      edge, 12, along_z);
        }
    }
    else if (name == "spear") {
        mesh.rod({0, -.52F, 0}, {0, 1.47F, 0}, .019F, wood);
        mesh.loft({}, {{-.55F, .008F, .008F}, {-.50F, .022F, .022F}, {-.425F, .021F, .021F}},
                  steel);
        mesh.rod({0, -.12F, 0}, {0, .12F, 0}, .021F, leather);
        mesh.loft({}, {{1.325F, .023F, .023F}, {1.445F, .018F, .018F}, {1.49F, .017F, .012F}},
                  steel);
        for (float y : {1.34F, 1.37F})
            mesh.rod({0, y, 0}, {0, y + .009F, 0}, .024F, brass);
        mesh.loft({},
                  {{1.455F, .011F, .008F},
                   {1.493F, .052F, .014F},
                   {1.553F, .059F, .013F},
                   {1.69F, .029F, .007F},
                   {1.77F, .001F, .001F}},
                  edge, 4);
    }
    else if (name == "shield") {
        // The boss faces local -Z. Follow the same heater outline for the panel and rim.
        constexpr std::array outline{Ring{-.52F, .012F, .012F}, Ring{-.38F, .205F, .024F},
                                     Ring{-.2F, .343F, .039F},  Ring{.04F, .397F, .047F},
                                     Ring{.415F, .402F, .034F}, Ring{.49F, .367F, .024F}};
        mesh.loft({}, outline, {.074F, .155F, .226F}, 24);
        for (float sign : {-1.F, 1.F}) {
            V prev{0, -.525F, 0};
            for (auto ring : outline) {
                V const point{sign * ring.x_radius, ring.y, 0};
                mesh.rod(prev, point, .017F, brass);
                mesh.oval(point, {.021F, .021F, .024F}, brass);
                prev = point;
            }
            mesh.rod({0, .505F, 0}, prev, .017F, brass);
            mesh.rod({0, sign * .102F, .025F}, {0, sign * .102F, .103F}, .016F, steel);
        }
        mesh.rod({0, -.115F, .103F}, {0, .115F, .103F}, .021F, leather);
        mesh.oval({0, 0, -.042F}, {.145F, .145F, .022F}, brass);
        mesh.oval({0, 0, -.049F}, {.112F, .112F, .076F}, steel);
        for (int i = 0; i < 8; ++i) {
            float const a = i * glm::quarter_pi<float>();
            mesh.oval({.127F * std::cos(a), .127F * std::sin(a), -.053F}, V{.009F}, edge);
        }
    }
    else if (name == "bowstring")
        mesh.rod({0, 0, -1}, {0, 0, 0}, .0028F, {.88F, .78F, .59F});
    else if (name == "arrow" || name == "broadhead" || name == "bodkin") {
        // The simulation tracks the tip at the origin and nocks the tail at +0.8 m.
        bool const bodkin = name == "bodkin";
        float const blade = bodkin ? .013F : name == "broadhead" ? .047F : .023F;
        float const neck = bodkin ? .11F : .075F;
        mesh.loft({},
                  {{0, .0008F, .0008F},
                   {neck, blade, bodkin ? .012F : .006F},
                   {neck + .009F, .009F, .009F},
                   {neck + .033F, .009F, .009F}},
                  steel, 4, along_z);
        mesh.rod({0, 0, neck}, {0, 0, .8F}, .007F, wood * 1.6F);
        for (int i = 0; i < 3; ++i) {
            auto const turn = glm::angleAxis(i * glm::two_pi<float>() / 3.F, V{0, 0, 1});
            mesh.loft({},
                      {{.64F, .003F, .001F, 0, .007F},
                       {.741F, .017F, .002F, 0, .021F},
                       {.77F, .014F, .001F, 0, .019F},
                       {.777F, .003F, .001F, 0, .007F}},
                      i == 0 ? V{.54F, .083F, .039F} : V{.86F, .77F, .57F}, 6, turn * along_z);
        }
        mesh.rod({0, 0, .774F}, {0, 0, .79F}, .0085F, leather);
    }
    else if (name == "bow" || name == "longbow" || name == "shortbow" || name == "recurve" ||
             name == "crossbow") {
        bool const crossbow = name == "crossbow";
        if (crossbow) {
            auto const along_x = glm::angleAxis(-glm::half_pi<float>(), V{0, 0, 1});
            mesh.loft({0, -.05F, 0},
                      {{-.22F, .058F, .033F, 0, .02F},
                       {-.17F, .056F, .036F, 0, .018F},
                       {.03F, .031F, .03F},
                       {.15F, .043F, .033F},
                       {.55F, .031F, .028F}},
                      wood, 8, along_x);
            for (float z : {-.015F, .015F})
                mesh.rod({-.19F, -.015F, z}, {.55F, -.015F, z}, .008F, steel);
            mesh.rod({.16F, -.063F, 0}, {.111F, -.158F, 0}, .028F, leather);
            mesh.rod({.044F, -.056F, 0}, {.068F, -.112F, 0}, .007F, brass);
        }
        // The outer rings meet the animated string in WorldPresentation::update_archery.
        float const half = name == "longbow" ? .75F : name == "shortbow" ? .386F : .48F;
        auto const rotation = crossbow ? along_z : glm::quat{1, 0, 0, 0};
        std::array<Ring, 33> limbs;
        for (int i = -16; i <= 16; ++i) {
            float const t = i / 16.F, bend = t * t;
            float const hook = glm::max(0.F, 4 * std::abs(t) - 3);
            float const x =
                name == "recurve" ? .5F - .47F * bend + .19F * hook * hook : .5F - .365F * bend;
            // Leave the arrow a straight path through the riser, just above the grip.
            float const offset =
                crossbow ? .044F * (1 - bend)
                         : .035F * (1 - glm::smoothstep(0.F, .075F, half * std::abs(t)));
            limbs[i + 16] = {half * t, .017F - .008F * bend, .022F - .013F * bend, offset, x};
        }
        mesh.loft({}, limbs, crossbow ? steel : wood, 10, rotation);
        for (auto tip : {limbs.front(), limbs.back()})
            mesh.oval(rotation * V{tip.x_offset, tip.y, 0}, {.014F, .014F, .014F}, brass);
        if (!crossbow) {
            auto const bottom = V{.5F - .0072F / (half * half), -.14F, 0};
            auto const top = V{.5F, -.029F, .02F};
            mesh.rod(bottom, top, .026F, leather);
            for (auto end : {bottom, top})
                mesh.rod(end - V{0, .006F, 0}, end + V{0, .006F, 0}, .028F, brass);
        }
    }
    else
        throw Error("unknown builtin inventory model {}", name);
    return scene::ModelDefinition::Source{std::move(vertices), std::move(indices)};
}

scene::ModelDefinition::Source make_torch_model()
{
    ProfileMesh mesh;
    mesh.loft({}, {{-.18F, .023F, .023F}, {.32F, .032F, .032F}, {.39F, .051F, .051F}},
              {.25F, .12F, .045F});
    mesh.loft({}, {{.327F, .046F, .046F}, {.38F, .062F, .062F}, {.46F, .057F, .057F}},
              {.102F, .045F, .019F});
    for (float y : {.363F, .394F, .425F})
        mesh.loft({0, y, 0}, {{0, .066F, .066F}, {.018F, .064F, .064F}}, {.45F, .216F, .077F}, 12,
                  glm::angleAxis(.11F, glm::vec3{1, 0, 0}));
    return {std::move(mesh.vertices), std::move(mesh.indices)};
}

scene::ModelDefinition::Source make_flashlight_model()
{
    ProfileMesh mesh;
    auto const forward = glm::angleAxis(-glm::half_pi<float>(), glm::vec3{1, 0, 0});
    mesh.loft({},
              {{0, .03F, .03F},
               {.012F, .033F, .033F},
               {.024F, .028F, .028F},
               {.157F, .028F, .028F},
               {.188F, .045F, .045F},
               {.238F, .045F, .045F}},
              {.086F, .103F, .115F}, 20, forward);
    for (float z : {.028F, .048F, .068F, .088F, .108F, .128F, .148F})
        mesh.loft({0, 0, -z}, {{0, .03F, .03F}, {.009F, .03F, .03F}}, {.035F, .04F, .044F}, 16,
                  forward);
    mesh.loft({}, {{.222F, .046F, .046F}, {.239F, .046F, .046F}}, {.27F, .285F, .31F}, 20, forward);
    mesh.loft({}, {{.239F, .039F, .039F}, {.24F, .039F, .039F}}, {.95F, .95F, .75F}, 20, forward);
    return {std::move(mesh.vertices), std::move(mesh.indices)};
}

scene::AnimationClip breathing_idle(std::size_t torso)
{
    // Expand from the base of the torso, with a longer exhale and no head turn.
    constexpr float inhale = 1.7F, duration = 4.F;
    std::vector<float> times;
    std::vector<glm::vec3> scales;
    for (int i = 0; i <= 32; ++i) {
        float const t = duration * i / 32;
        float const phase = t < inhale ? t / inhale : (duration - t) / (duration - inhale);
        float const amount = glm::smoothstep(0.F, 1.F, phase);
        times.push_back(t);
        scales.emplace_back(1.F, 1.F + .004F * amount, 1.F + .008F * amount);
    }
    return {.name = "Idle",
            .channels = {{.node = torso,
                          .path = scene::AnimationChannel::Path::Scale,
                          .times = std::move(times),
                          .values = std::move(scales)}}};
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
    glm::quat const rest{1, 0, 0, 0};
    auto const down = glm::angleAxis(glm::radians(-25.0F), glm::vec3{1, 0, 0});
    scene::AnimationClip nod{
        .name = "Nod",
        .channels = {{.node = 1,
                      .path = scene::AnimationChannel::Path::Rotation,
                      .times = {0.0F, 0.3F, 0.6F, 0.9F, 1.2F, 3.0F},
                      .values = std::vector<glm::quat>{rest, down, rest, down, rest, rest}}}};
    return scene::ModelDefinition::Source{
        std::move(meshes), std::move(nodes), {breathing_idle(0), std::move(nod)}};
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
