#include "lc1/game/session/player-prediction.hpp"
#include "lc1/game/character/character.hpp"
#include "lc1/game/physics/world-collision.hpp"

#include <algorithm>
#include <cmath>

namespace lc1 {
void PlayerPrediction::submit(std::uint64_t sequence, PlayerControls const &controls,
                              Clock::time_point sent)
{
    pending_.push_back({sequence, sent, controls.view, controls.movement, controls.gait,
                        controls.jump && !controls.crouch, controls.flight_vertical,
                        controls.debug_flight_speed});
}

void PlayerPrediction::apply(Continent const &continent, PlayerId player,
                             WorldSnapshot const &server, WorldSnapshot &frame,
                             std::uint32_t tick_rate, Clock::time_point received,
                             Clock::time_point now)
{
    auto it = server.players.find(player);
    if (it == server.players.end() || !it->second.motion.can_act) {
        *this = {};
        return;
    }
    auto const &binding = it->second;
    if (base_ && base_->character != binding.character_id)
        *this = {};

    auto &actor = frame.local_player(player);
    auto const &authoritative = server.player(player);
    bool const mounted = server.campaign &&
                         std::ranges::contains(server.campaign->horses, actor.keyid, &Horse::rider);
    std::vector<CharacterObstacle> bodies;
    bodies.reserve(server.characters.size());
    for (auto const &other : server.characters) {
        if (other.keyid != actor.keyid && !other.dead && !other.pose.debug_flying)
            bodies.push_back(
                {other.pose.position(), other.pose.body.half_width, other.pose.body.height});
    }
    if (server.campaign)
        for (auto const &horse : server.campaign->horses)
            if (!horse.rider && !horse.dead())
                bodies.push_back({horse.position(), Horse::radius, Horse::body.height});
    WorldCollision collision{continent, server.trees, server.ore_nodes, &server.terrain, bodies};

    auto const seconds = [](Clock::duration span) {
        return std::chrono::duration<float>(span).count();
    };
    constexpr float max_prediction_seconds = .25F;

    struct Sample {
        CharacterPose pose;
        glm::vec2 horizontal_velocity;
        bool moving;
        bool running;
        std::optional<TimedCharacterAnimation> animation{};
    };

    auto sample = [&](Base const &base) {
        Sample result{base.pose, authoritative.horizontal_velocity, authoritative.moving,
                      authoritative.running};
        auto &pose = result.pose;
        auto const &limits = base.motion;
        auto const &animated = limits.animation;
        auto const *profile =
            animated ? &server.definitions->motion_profiles.at(animated->profile) : nullptr;
        auto animation = animated ? animated->state : AnimationMotionState{};
        CharacterMotion physics{limits.motion};
        if (pose.debug_flying)
            physics.set_debug_flying(true);
        auto &position = pose.world_transform.position;
        auto &yaw = pose.world_transform.rotation.y;
        auto cursor = base.tick_time;
        // Don't keep walking away from a stalled server. Look remains responsive.
        float budget = max_prediction_seconds;
        auto advance = [&](Input const &input, Clock::time_point end) {
            // Late inputs still carry turns and edges, but cannot rewind the physics clock.
            end = std::max(cursor, end);
            auto const dt = std::min(budget, seconds(end - cursor) * base.rate);
            cursor = end;
            budget -= dt;
            auto intent = input.view.preview(pose, input.movement);
            if (input.jump && limits.can_jump)
                physics.request_jump();
            if (dt <= 0)
                return;
            auto const from = position;
            intent.gait = input.gait;
            if (!mounted && !pose.debug_flying)
                intent.limit_directional_movement();
            if (animated) {
                auto const step =
                    animation.advance(dt, *profile, animated->limits, intent, collision, pose.body,
                                      physics, pose.world_transform);
                result.moving = step.moving;
                result.running = step.running;
            }
            else {
                auto const direction = walking_direction({intent.move.x, 0, intent.move.y});
                float const speed = intent.gait == Gait::Sprint ? limits.sprint
                                    : intent.gait == Gait::Run  ? limits.run
                                                                : limits.walk;
                if (intent.face_movement && speed > 0)
                    yaw = std::remainder(
                        turn_yaw(yaw, direction, limits.turn_degrees_per_second * dt), 360.F);
                auto velocity = direction * speed;
                if (pose.debug_flying) {
                    velocity.y = input.vertical * speed;
                    velocity *= input.flight_speed;
                }
                if (velocity != glm::vec3{} || !physics.on_ground() || physics.jump_pending())
                    physics.update(dt, collision, pose.body, position, velocity);
                if (!input.sequence)
                    return;
                result.moving = position.x != from.x || position.z != from.z;
                result.running = result.moving && intent.gait != Gait::Walk && speed > limits.walk;
            }
            auto const delta = position - from;
            result.horizontal_velocity = glm::vec2{delta.x, delta.z} / dt;
        };
        // A render input is a change of held state, not a whole simulation tick.
        // Merge only when rebasing on a snapshot. Advancing the render clock alone
        // must never retroactively change a short key press into a full tick.
        advance(held_, pending_.empty() ? now : pending_.front().sent);
        auto const tick = std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>{1. / (tick_rate * base.rate)});
        for (std::size_t i = 0; i < pending_.size();) {
            auto input = pending_[i++];
            while (cursor + tick <= base.received && i < pending_.size() &&
                   pending_[i].sent < cursor + tick) {
                auto next = pending_[i++];
                next.view.merge_previous(input.view);
                next.jump |= input.jump;
                input = next;
            }
            advance(input, i < pending_.size() ? pending_[i].sent : now);
        }
        if (profile)
            result.animation = animation.sample(*profile);
        return result;
    };
    auto residual = [&](Base const &base) {
        float const age = seconds(now - base.received) * base.rate * tick_rate;
        return correction_ * (1.F - std::clamp(age, 0.F, 1.F));
    };
    bool const changed = !base_ || base_->tick != server.tick || base_->rate != server.time_rate;
    std::optional<glm::vec3> before;
    if (changed) {
        if (base_)
            before = sample(*base_).pose.position() + residual(*base_);
        while (!pending_.empty() && pending_.front().sequence <= binding.input_sequence) {
            held_ = pending_.front();
            pending_.pop_front();
        }
        held_.view.look_delta = {};
        held_.view.view_changed = held_.jump = false;
        // Acknowledgements retire inputs. Only the tick count measures simulated time.
        auto tick_time = pending_.empty() ? received : std::min(received, pending_.front().sent);
        if (base_ && base_->rate == server.time_rate) {
            auto const elapsed = std::chrono::duration<double>{double(server.tick - base_->tick) /
                                                               (tick_rate * server.time_rate)};
            auto const next =
                base_->tick_time + std::chrono::duration_cast<Clock::duration>(elapsed);
            if (seconds(received - next) * server.time_rate < max_prediction_seconds)
                tick_time = std::min(next, received);
        }
        // Keep the entire first step when the server still reports an idle player.
        if (binding.motion.motion.on_ground && held_.movement == glm::vec2{}) {
            auto const start = std::ranges::find_if(pending_, [](auto const &input) {
                return input.movement != glm::vec2{} || input.jump;
            });
            if (start != pending_.end())
                tick_time = std::min(tick_time, start->sent);
        }
        base_ = Base{binding.character_id, server.tick,    tick_time,       received,
                     authoritative.pose,   binding.motion, server.time_rate};
    }
    auto const predicted = sample(*base_);
    actor.pose = predicted.pose;
    if (predicted.animation)
        actor.timed_animation = predicted.animation;
    if (predicted.animation || !actor.timed_animation) {
        actor.horizontal_velocity = predicted.horizontal_velocity;
        actor.moving = predicted.moving;
        actor.running = predicted.running;
    }
    if (before) {
        // Smooth only presentation. Never feed the visual offset back into physics.
        correction_ = *before - actor.pose.position();
        if (glm::length(correction_) > actor.pose.body.height)
            correction_ = {};
    }
    actor.pose.world_transform.position += residual(*base_);
}
} // namespace lc1
