#include "lc1/game/character/character.hpp"

#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/physics/world-collision.hpp"

#include <rfl/enums.hpp>
#include <rfl/yaml.hpp>

#include <algorithm>

#include <cmath>
#include <fstream>

namespace lc1 {
namespace motion_config {

struct MotionClipConfig {
    float duration;
    rfl::DefaultVal<float> speed_from;
    rfl::DefaultVal<float> speed_to;
    rfl::DefaultVal<CharacterAnimation> next{CharacterAnimation::Idle};
    rfl::DefaultVal<float> next_phase;
    rfl::DefaultVal<float> turn;
};

struct MotionFile {
    rfl::DefaultVal<std::array<float, 2>> attack_window{
        {combat::windup / combat::swing_duration, combat::active_end / combat::swing_duration}};
    std::map<std::string, MotionClipConfig> actions;
};

} // namespace motion_config

namespace {
bool loops(CharacterAnimation clip)
{
    return clip == CharacterAnimation::Idle || clip == CharacterAnimation::Walk ||
           clip == CharacterAnimation::Sprint;
}

} // namespace

AnimationMotion const &MotionProfiles::load(std::string const &id)
{
    if (auto found = profiles_.find(id); found != profiles_.end())
        return found->second;
    if (id.empty() ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
            std::string::npos)
        throw Error("invalid movement_profile {}", id);
    auto const path = root_ / (id + ".motion.yaml");
    std::ifstream stream{path};
    if (!stream)
        throw Error("cannot open animation motion file {}", path.string());
    auto const file =
        rfl::yaml::read<motion_config::MotionFile, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!file)
        throw Error("cannot read animation motion file {}: {}", path.string(), file.error().what());
    auto const [attack_start, attack_end] = file->attack_window.value();
    if (!(attack_start >= 0 && attack_start < attack_end && attack_end <= 1))
        throw Error("invalid attack window in {}", path.string());
    AnimationMotion motion{.id = id,
                           .attack_start = attack_start * combat::swing_duration,
                           .attack_end = attack_end * combat::swing_duration};
    for (auto const &[name, entry] : file->actions) {
        auto const action = rfl::string_to_enum<CharacterAnimation>(name);
        if (!action || *action == CharacterAnimation::Count || !loops(entry.next.value()) ||
            !(entry.next_phase.value() >= 0 && entry.next_phase.value() < 1) ||
            !std::isfinite(entry.turn.value()) || !std::isfinite(entry.speed_from.value()) ||
            !std::isfinite(entry.speed_to.value()) || entry.speed_from.value() < 0 ||
            entry.speed_to.value() < 0)
            throw Error("invalid animation motion action {} in {}", name, path.string());
        if (!std::isfinite(entry.duration) || entry.duration <= 0)
            throw Error("invalid duration for {} in {}", name, path.string());
        motion.clips[static_cast<std::size_t>(*action)] = {
            entry.duration,     entry.speed_from.value(), entry.speed_to.value(),
            entry.next.value(), entry.next_phase.value(), entry.turn.value()};
    }
    for (auto const action :
         {CharacterAnimation::Idle, CharacterAnimation::Walk, CharacterAnimation::Sprint})
        if (motion[action].duration == 0)
            throw Error("animation motion file {} is missing {}", path.string(),
                        rfl::enum_to_string(action));
    return profiles_.emplace(id, std::move(motion)).first->second;
}

std::optional<TimedCharacterAnimation> Character::timed_animation() const
{
    if (dead() || reacting_to_hit()) {
        auto const action = dead() ? CharacterAnimation::Death : CharacterAnimation::HitReact;
        auto const duration = animation_motion_ ? (*animation_motion_)[action].duration : 0;
        return TimedCharacterAnimation{
            action, reaction_time_,
            duration > 0 ? duration : (dead() ? combat::death_duration : combat::hit_duration)};
    }
    if (!timed_motion_ || debug_flying())
        return std::nullopt;
    if (melee_.active() && !loadout_.main_hand())
        return std::nullopt; // Punches use the attack phase directly.
    if (melee_.active())
        return TimedCharacterAnimation{CharacterAnimation::Attack,
                                       melee_.progress() * melee_.duration(), melee_.duration()};
    return timed_motion_->sample(*animation_motion_);
}

bool Character::uses_animation_motion() const
{
    return timed_motion_ && !mounted_ && fall_.remaining <= 0 && !debug_flying();
}

AnimationMotionState::Limits Character::animation_motion_limits() const
{
    bool const preparing = preparing_attack();
    return {.run_speed = run_speed(),
            .speed_scale = posture_.speed_scale(settings_) *
                           (preparing ? settings_.preparation_move_scale : 1.F),
            .can_run = !preparing && posture_.upright(),
            .exhausted = stamina_.exhausted()};
}

void Character::update_animation_motion(float delta_seconds, WorldCollision const &collision,
                                        CharacterIntent const &intent)
{
    if (dead() || reacting_to_hit() || (!preparing_attack() && melee_.active())) {
        *timed_motion_ = {};
        motion_.update(delta_seconds, collision, collision_body(), transform_.position, {});
        moving_ = running_ = false;
        return;
    }

    auto const step =
        timed_motion_->advance(delta_seconds, *animation_motion_, animation_motion_limits(), intent,
                               collision, collision_body(), motion_, transform_);
    moving_ = step.moving;
    running_ = step.running;
    ambient_requests_blocked_ |= timed_motion_->action != CharacterAnimation::Idle;
}

AnimationMotionState::Step
AnimationMotionState::advance(float delta_seconds, AnimationMotion const &profile, Limits limits,
                              CharacterIntent const &intent, WorldCollision const &collision,
                              CharacterBody const &body, CharacterMotion &motion,
                              scene::Transform &transform)
{
    auto &yaw = transform.rotation.y;
    auto const start = [&](CharacterAnimation clip, CharacterAnimation fallback) {
        action = profile[clip].duration > 0 ? clip : fallback;
        seconds = 0;
        turn_start = yaw;
    };
    auto const before = transform.position;
    bool running = false;
    glm::vec3 const move{intent.move.x, 0, intent.move.y};
    float const strength = std::min(glm::length(move), 1.0F);
    bool const wants_move = strength > 0;
    bool const sprint = limits.can_run && intent.gait != Gait::Walk;
    // A direct view can keep turning during a start or stop, between loop boundaries.
    if (intent.body_yaw)
        yaw = std::remainder(*intent.body_yaw, 360.F);
    auto const facing =
        wants_move && intent.face_movement ? move : intent.body_direction.value_or(glm::vec3{});
    auto const target_yaw =
        facing.x != 0 || facing.z != 0 ? glm::degrees(std::atan2(-facing.x, -facing.z)) : yaw;

    while (delta_seconds > 0) {
        float const turn = std::remainder(target_yaw - yaw, 360.0F);
        float const turn_size = std::abs(turn);
        bool const left = turn > 0;
        if (loops(action)) {
            bool const idle = action == CharacterAnimation::Idle;
            bool const sprinting = action == CharacterAnimation::Sprint;
            auto const &loop = profile[action];
            float const half_cycle = loop.duration * 0.5F;
            bool const left_foot = seconds == 0;
            bool const planted = left_foot || seconds == half_cycle;
            if (idle && !intent.body_yaw && turn_size >= 67.5F) {
                start(turn_size >= 135 ? (left ? CharacterAnimation::TurnLeft180
                                               : CharacterAnimation::TurnRight180)
                                       : (left ? CharacterAnimation::TurnLeft90
                                               : CharacterAnimation::TurnRight90),
                      CharacterAnimation::Idle);
                if (action == CharacterAnimation::Idle)
                    yaw = target_yaw;
            }
            else if (idle && wants_move) {
                yaw = target_yaw;
                start(sprint ? CharacterAnimation::SprintStart : CharacterAnimation::WalkStart,
                      sprint ? CharacterAnimation::Sprint : CharacterAnimation::Walk);
            }
            else if (!idle && planted &&
                     (!wants_move || (turn_size >= 67.5F && intent.face_movement))) {
                start(sprinting ? (left_foot ? CharacterAnimation::SprintStopLeft
                                             : CharacterAnimation::SprintStopRight)
                                : (left_foot ? CharacterAnimation::WalkStopLeft
                                             : CharacterAnimation::WalkStopRight),
                      CharacterAnimation::Idle);
            }
            else if (!idle && left_foot && sprinting != sprint) {
                start(sprinting ? CharacterAnimation::SprintToWalk
                                : CharacterAnimation::WalkToSprint,
                      sprinting ? CharacterAnimation::Walk : CharacterAnimation::Sprint);
            }
            else if (!idle && left_foot && intent.face_movement && turn_size >= 22.5F) {
                start(sprinting ? (left ? CharacterAnimation::SprintTurnLeft
                                        : CharacterAnimation::SprintTurnRight)
                                : (left ? CharacterAnimation::WalkTurnLeft
                                        : CharacterAnimation::WalkTurnRight),
                      sprinting ? CharacterAnimation::Sprint : CharacterAnimation::Walk);
                if (loops(action))
                    yaw = target_yaw;
            }
            else if (idle || (wants_move && (intent.body_yaw || turn_size < 22.5F))) {
                yaw = target_yaw;
            }
        }

        auto const &clip = profile[action];
        bool const looping = loops(action);
        float const boundary =
            looping && action != CharacterAnimation::Idle && seconds < clip.duration * 0.5F
                ? clip.duration * 0.5F
                : clip.duration;
        float const sprint_speed = profile[CharacterAnimation::Sprint].speed_to;
        float const rate = sprint && (intent.gait == Gait::Run || limits.exhausted) &&
                                   sprint_speed > limits.run_speed &&
                                   (action == CharacterAnimation::Sprint ||
                                    action == CharacterAnimation::SprintStart ||
                                    action == CharacterAnimation::WalkToSprint)
                               ? limits.run_speed / sprint_speed
                               : 1.F;
        float const step =
            rate > 0 ? std::min(delta_seconds, (boundary - seconds) / rate) : delta_seconds;
        float const previous = seconds / clip.duration;
        seconds = std::min(boundary, seconds + step * rate);
        float const progress = seconds / clip.duration;
        if (clip.turn != 0) {
            yaw = std::remainder(turn_start + clip.turn * progress * progress * (3 - 2 * progress),
                                 360.F);
        }
        bool const stopping = clip.speed_from > 0 && clip.speed_to == 0;
        if (wants_move && !stopping && clip.turn == 0) {
            move_direction =
                intent.face_movement ? horizontal_direction(yaw) : move / glm::length(move);
        }
        else if (clip.turn != 0) {
            move_direction = horizontal_direction(yaw);
        }
        float const speed = std::lerp(clip.speed_from, clip.speed_to, (previous + progress) * 0.5F);
        motion.update(step, collision, body, transform.position,
                      move_direction * speed * rate * limits.speed_scale *
                          (wants_move && !stopping ? strength : 1));
        running = limits.can_run && speed > profile[CharacterAnimation::Walk].speed_to;
        delta_seconds -= step;
        if (seconds == clip.duration) {
            action = looping ? action : clip.next;
            seconds = looping ? 0.F : clip.next_phase * profile[action].duration;
        }
    }
    auto const displacement = transform.position - before;
    return {.moving = glm::length(glm::vec2{displacement.x, displacement.z}) > 0.0001F,
            .running = running};
}

} // namespace lc1
