#include "lc1/game/character/character.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/terrain/terrain.hpp"
#include "lc1/game/world/interactable.hpp"
#include "lc1/game/world/tree.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lc1 {
namespace {
constexpr float blade_radius = 0.03F;
constexpr float sweep_sample_metres = 0.025F;
constexpr float sweep_sample_degrees = 2.0F;

bool finite(glm::vec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

glm::vec3 horizontal_direction(float degrees)
{
    float const angle = glm::radians(degrees);
    return {-std::sin(angle), 0.0F, -std::cos(angle)};
}

CharacterBody scaled_body(CharacterBody body, CharacterProportions proportions)
{
    auto const leg_extension = body.height * 0.55F * (proportions.leg_height_scale - 1);
    body.height = (body.height + leg_extension) * proportions.scale;
    body.eye_height = (body.eye_height + leg_extension) * proportions.scale;
    body.half_width *= proportions.scale;
    body.step_height *= proportions.scale;
    body.ground_snap_distance *= proportions.scale;
    return body;
}

CharacterBody crouched_body(CharacterBody body, float amount, float prone = 0)
{
    float const scale = glm::mix(1 - 0.2F * glm::smoothstep(0.0F, 1.0F, amount), 0.22F,
                                 glm::smoothstep(0.0F, 1.0F, prone));
    body.height *= scale;
    body.eye_height *= scale;
    return body;
}

} // namespace

Character::Character(Continent const &continent, scene::Transform transform, CharacterInit config,
                     CharacterBody body, CharacterMotionSettings motion_settings,
                     float crouch_amount, CharacterProportions proportions, Terrain const *terrain)
    : keyid_(config.keyid), name_(std::move(config.name)), gender_(config.gender), age_(config.age),
      party_(config.party), level_(config.level), archery_(config.archery),
      recruitment_(config.recruitment), renown_(config.renown),
      combat_behavior_(config.combat_behavior), courage_(config.courage), morale_(config.morale),
      routing_(config.routing), equipment_(std::move(config.equipment)),
      main_hand_(config.main_hand),
      model_(std::make_shared<ModelConfig const>(std::move(config.model))),
      animation_motion_(std::move(config.animation_motion)), control_style_(config.control_style),
      health_lost_(config.health_lost), settings_(config.settings),
      base_walk_speed_(config.base_walk_speed), run_speed_bonus_(config.run_speed_bonus),
      body_(body), proportions_(proportions), crouch_amount_(crouch_amount),
      bag_{game::default_bag_capacity}, transform_(transform), terrain_(terrain), motion_([&] {
          if (!std::isfinite(body.half_width) || body.half_width <= 0.0F ||
              !std::isfinite(body.height) || body.height <= 0.0F ||
              !std::isfinite(body.eye_height) || body.eye_height < 0.0F ||
              body.eye_height > body.height || !std::isfinite(body.step_height) ||
              body.step_height < 0.0F || !std::isfinite(body.ground_snap_distance) ||
              body.ground_snap_distance < 0.0F)
              throw Error("invalid character body");
          if (!std::isfinite(crouch_amount) || crouch_amount < 0 || crouch_amount > 1)
              throw Error("invalid crouch amount");
          if (!std::isfinite(proportions.scale) || proportions.scale <= 0 ||
              !std::isfinite(proportions.leg_height_scale) || proportions.leg_height_scale <= 0)
              throw Error("invalid character proportions");
          if (transform.rotation.x != 0.0F || transform.rotation.z != 0.0F ||
              transform.scale != glm::vec3{1.0F})
              throw Error("ground character needs an upright, unscaled world transform");
          auto const collision = collision_body();
          if (!WorldCollision{continent, {}, {}, terrain_}.can_stand(
                  transform.position, collision.half_width, collision.height))
              throw Error("character spawn is obstructed or outside the continent");
          return CharacterMotion{WorldCollision{continent, {}, {}, terrain_}, collision_body(),
                                 transform_.position, motion_settings};
      }())
{
    if (!level_.allows_health_loss(health_lost_))
        throw Error("invalid character health");
    if (!std::isfinite(base_walk_speed_) || base_walk_speed_ < 0 ||
        !std::isfinite(run_speed_bonus_) || run_speed_bonus_ < 0)
        throw Error("character movement speeds must be finite and nonnegative");
    set_body_yaw(transform_.rotation.y);
    weapon_attack_cooldown_ = config.attack_recovery;
    if (animation_motion_) {
        timed_motion_.emplace();
        reaction_time_ = reaction_limit();
    }
    if (config.hit_reaction > 0)
        reaction_time_ = std::max(0.F, reaction_limit() - config.hit_reaction);
    if (config.thrust) {
        attack_direction_ = config.thrust->direction.value();
        attack_direction_locked_ = true;
        unarmed_attack_ = config.thrust->unarmed;
        attack_property_ = unarmed_attack_ ? WeaponProperty{.attack = settings_.unarmed_damage,
                                                            .range = settings_.unarmed_reach}
                                           : main_hand_->definition().property();
        attack_duration_ = attack_property_.attack_duration;
        if (animation_motion_)
            attack_duration_ = std::max(attack_duration_,
                                        (*animation_motion_)[CharacterAnimation::Attack].duration);
        attack_elapsed_ = config.thrust->elapsed;
        for (auto id : config.thrust->victims)
            attack_victims_.push_back(CharacterId{id});
    }
}

std::optional<MeleeProgress> Character::melee_progress() const
{
    if (attack_elapsed_ >= combat::swing_duration || preparing_attack_ || timed_motion_ ||
        (!unarmed_attack_ && main_hand_ &&
         main_hand_->definition().action() != WeaponAction::MeleeAttack))
        return {};
    MeleeProgress state{attack_elapsed_, unarmed_attack_ || !main_hand_, {}, attack_direction_};
    for (auto id : attack_victims_)
        state.victims.push_back(id.value);
    return state;
}

float Character::remaining_reaction() const
{
    return reacting_to_hit() ? reaction_limit() - reaction_time_ : 0.F;
}

Character::~Character() = default;

void Character::wake()
{
    if (wake_queue_) {
        wake_queue_->push_back(sleep_slot_);
        wake_queue_ = nullptr;
    }
}

void Character::set_interactable(std::unique_ptr<Interactable> interactable)
{
    interactable_ = std::move(interactable);
}

std::uint32_t Character::faction() const
{
    return party_->faction();
}

std::uint32_t Character::ammunition() const
{
    if (bag_.quantity_of(preferred_ammo_))
        return preferred_ammo_;
    for (auto *type : {&game::arrow, &game::bodkin, &game::broadhead})
        if (bag_.quantity_of(type->keyid))
            return type->keyid;
    return 0;
}

void Character::apply_intent(float delta_seconds, CharacterIntent const &intent)
{
    wake();
    if (!std::isfinite(intent.debug_flight_speed) || intent.debug_flight_speed < 0.1F ||
        intent.debug_flight_speed > 100 || !std::isfinite(intent.flight_vertical) ||
        std::abs(intent.flight_vertical) > 1 || !finite(intent.move) ||
        (intent.remaining_distance &&
         (!std::isfinite(*intent.remaining_distance) || *intent.remaining_distance < 0)) ||
        (intent.body_yaw && !std::isfinite(*intent.body_yaw)) ||
        (intent.body_direction && !finite(*intent.body_direction)) ||
        (intent.look && !finite(*intent.look)))
        throw Error("invalid character intent");

    if (intent.toggle_debug_flight)
        motion_.set_debug_flying(!debug_flying());

    if (intent.toggle_prone && on_ground() && !debug_flying())
        prone_ = !prone_;

    ambient_requests_blocked_ = prone_ || prone_amount_ > 0 || intent.jump ||
                                intent.gait == Gait::Sprint || intent.crouch ||
                                crouch_amount_ > 0 || intent.move != glm::vec2{};

    // Pose changes come first so an intent that supplies both orientation and movement
    // applies them in a fixed order: body yaw, body direction, then look target.
    bool const direct_movement = !timed_motion_ || debug_flying();
    if (intent.body_yaw && direct_movement)
        set_body_yaw(*intent.body_yaw);
    if (intent.body_direction && direct_movement &&
        !(intent.face_movement && intent.move != glm::vec2{}))
        turn_toward(*intent.body_direction, delta_seconds);
    if (intent.look)
        set_look_angles(intent.look->x, intent.look->y);

    if (intent.nod)
        ++nod_sequence_;

    bow_release_ = std::max(0.F, bow_release_ - delta_seconds / .28F);
    if (!bow_draw_)
        draw_seconds_ = 0;
    weapon_attack_cooldown_ = std::max(0.0F, weapon_attack_cooldown_ - delta_seconds);
    if (preparing_attack_) {
        if (!attack_direction_locked_ && intent.attack_direction) {
            attack_direction_ = *intent.attack_direction;
            attack_direction_locked_ = true;
        }
        if (intent.release_attack) {
            preparing_attack_ = false;
            weapon_attack_cooldown_ = settings_.attack_cooldown_seconds;
        }
        else if (!intent.hold_attack) {
            preparing_attack_ = false;
            attack_elapsed_ = combat::swing_duration;
            weapon_attack_cooldown_ = 0;
        }
    }
    if (intent.swing_weapon) {
        auto const previous = attack_sequence_;
        if (main_hand_ && !intent.unarmed)
            main_hand_->use(*this);
        else
            begin_melee_attack(
                {.attack = settings_.unarmed_damage, .range = settings_.unarmed_reach});
        if (attack_sequence_ != previous) {
            unarmed_attack_ = intent.unarmed;
            if (!unarmed_attack_ && main_hand_ &&
                main_hand_->definition().action() == WeaponAction::DigTerrain)
                shovel_fill_ = intent.fill_soil;
            attack_direction_ = intent.attack_direction.value_or(AttackDirection::Overhead);
            attack_direction_locked_ = intent.attack_direction.has_value();
            preparing_attack_ = intent.hold_attack && !intent.release_attack;
        }
    }

    if (bow_draw_) {
        auto const aim = intent.point_direction;
        if (!intent.hold_attack && !intent.release_attack) {
            bow_draw_.reset();
        }
        else if (!finite(aim) || glm::dot(aim, aim) == 0) {
            throw Error("bow aim must be finite and nonzero");
        }
        else {
            auto const &weapon = main_hand_->definition();
            auto const profile = bow_profile(weapon.keyid());
            bool const crossbow = weapon.keyid() == game::crossbow.keyid;
            float const skill = archery_ * .01F;
            if (intent.hold_attack) {
                draw_seconds_ += delta_seconds;
                *bow_draw_ = std::min(1.F, *bow_draw_ + delta_seconds * (1 + .35F * skill) /
                                                            profile.draw_time);
                if (!crossbow || *bow_draw_ < 1)
                    stamina_ = std::max(0.F, stamina_ - delta_seconds * .09F);
            }
            auto const forward = glm::normalize(aim);
            auto const right = glm::cross(forward, glm::vec3{0, 1, 0});
            float const phase = draw_seconds_ * 4 + float(id().value % 17);
            float const sway =
                (1 - .72F * skill) *
                (.004F + (crossbow ? 0 : .084F * std::pow(std::max(0.F, .82F - stamina_), 2.F)));
            bow_aim_ = glm::normalize(forward +
                                      sway * (right * std::sin(phase) +
                                              glm::cross(right, forward) * std::cos(phase * 1.4F)));
            if (intent.release_attack) {
                float const power = *bow_draw_;
                bow_draw_.reset();
                auto const *ammo = game::find_resource(ammunition());
                if (ammo && (!crossbow || power >= 1) && bag_.remove(*ammo, 1)) {
                    auto const stats = weapon.property();
                    float const speed = intent.lob_fraction > 0
                                            ? profile.speed * intent.lob_fraction
                                            : std::lerp(12.F, profile.speed, power);
                    shot_ = Arrow{id(),
                                  ++shots_,
                                  eye_position(),
                                  bow_aim_ * speed,
                                  stats.attack * std::lerp(.35F, 1.F, power),
                                  stats.range * (intent.lob_fraction > 0 ? 1.4F : 1.F),
                                  ammo->keyid,
                                  crossbow ? 2.F : 0.F};
                    bow_release_ = 1;
                    weapon_attack_cooldown_ =
                        std::max(0.F, settings_.attack_cooldown_seconds -
                                          bow_profile(game::bow.keyid).draw_time) *
                        profile.recovery;
                }
            }
        }
    }

    // Resolve attacks first so attacking and jumping in the same tick cannot bypass the lock.
    if (!debug_flying() && !prone_ && intent.jump && !intent.crouch &&
        attack_elapsed_ >= combat::swing_duration)
        request_jump();
}

void Character::begin_melee_attack(WeaponProperty property)
{
    if (weapon_attack_cooldown_ > 0 || attack_elapsed_ < combat::swing_duration)
        return;
    weapon_attack_cooldown_ = settings_.attack_cooldown_seconds;
    ++attack_sequence_;
    attack_elapsed_ = 0;
    attack_duration_ = property.attack_duration;
    if (animation_motion_)
        attack_duration_ =
            std::max(attack_duration_, (*animation_motion_)[CharacterAnimation::Attack].duration);
    attack_property_ = property;
    attack_victims_.clear();
    attack_trees_.clear();
    attack_ores_.clear();
    shovel_fill_.reset();
}

void Character::toggle_flashlight()
{
    wake();
    flashlight_on_ = !flashlight_on_;
}

CompanionOrder Character::companion_order() const
{
    auto const *ai = ai_controller();
    return ai ? ai->companion_order().value_or(CompanionOrder::None) : CompanionOrder::None;
}

bool Character::accepts_ambient_requests() const
{
    return !dead() && !bow_draw_ && !reacting_to_hit() &&
           attack_elapsed_ >= combat::swing_duration && on_ground() && !ambient_requests_blocked_;
}

void Character::update(float delta_seconds, Continent const &continent, std::span<Tree const> trees,
                       std::span<OreNode const> ores, CharacterGrid const *grid, bool distant,
                       std::optional<glm::vec2> march)
{
    wake();
    if (!std::isfinite(delta_seconds) || delta_seconds < 0)
        throw Error("invalid character update time");
    attack_sweep_.reset();
    auto const *ai = ai_controller();
    // During fixed contact the next changes are attack, blade contact and
    // recovery. Keep the live swing timeline, even when a player takes over.
    if (distant && grid && ai && !dead() && !detained_ && !preparing_attack() &&
        !reacting_to_hit() && !timed_motion_ && !debug_flying() && !moving_ && !prone_ &&
        !prone_amount_ && !crouch_amount_ && stamina_ == 1 &&
        motion_.resting(grid->geometry_revision(), position(), collision_body())) {
        if (auto const *strike = ai->stationary_strike();
            strike && strike->body_direction &&
            glm::dot(*strike->body_direction, body_heading()) > .999999F) {
            auto const yaw = body_yaw();
            auto const seq = attack_sequence_;
            reaction_time_ = std::min(reaction_limit(), reaction_time_ + delta_seconds);
            if (weapon_attack_cooldown_ > delta_seconds &&
                attack_elapsed_ >= combat::swing_duration &&
                *strike->body_direction == body_heading()) {
                weapon_attack_cooldown_ -= delta_seconds;
                return;
            }
            apply_intent(delta_seconds, *strike);
            advance_attack(delta_seconds, false, position(),
                           seq != attack_sequence_ ? body_yaw() : yaw);
            if (attack_sweep_ && attack_direction_ == AttackDirection::Thrust &&
                attack_sweep_->from_yaw == body_yaw())
                attack_sweep_->fixed_thrust = true;
            return;
        }
    }
    bool const travel = distant && !dead() && !reacting_to_hit() && !preparing_attack() &&
                        attack_progress() >= 1 &&
                        (march || companion_order() == CompanionOrder::None) &&
                        (!ai || (!ai->engaged() && !ai->in_formation()));
    WorldCollision const collision{continent, trees, ores, terrain_, {}, grid, travel};
    // A newly fallen trunk can occupy a character's feet. Lift the body onto its
    // support surface before motion performs its strict starting-clearance check.
    if (!debug_flying()) {
        auto candidate = position();
        auto const body = collision_body();
        for (auto const &tree : trees) {
            if (!tree.fallen())
                continue;
            for (auto const &box : tree.collision_boxes())
                if (candidate.x + body.half_width > box.min.x &&
                    candidate.x - body.half_width < box.max.x &&
                    candidate.z + body.half_width > box.min.z &&
                    candidate.z - body.half_width < box.max.z && candidate.y < box.max.y &&
                    candidate.y + body.height > box.min.y)
                    candidate.y = box.max.y;
        }
        for (auto const &ore : ores) {
            auto const size = ore.size();
            auto const low = ore.position() - glm::vec3{size.x / 2, 0, size.z / 2};
            auto const high = low + size;
            if (candidate.x + body.half_width > low.x && candidate.x - body.half_width < high.x &&
                candidate.z + body.half_width > low.z && candidate.z - body.half_width < high.z &&
                candidate.y < high.y && candidate.y + body.height > low.y)
                candidate.y = high.y;
        }
        if (candidate != position() && collision.can_stand(candidate, body.half_width, body.height))
            transform_.position = candidate;
    }
    auto const from = position();
    float from_yaw = body_yaw();
    bool const blocked = detained_ || dead() || reacting_to_hit();
    reaction_time_ = std::min(reaction_limit(), reaction_time_ + delta_seconds);
    CharacterIntent intent{};
    if (!blocked && controller_) {
        if (march) {
            // Already resolved by the guide this tick. Keep the body, speed
            // limit and ground solver local so a blocked escort can fall behind.
            intent.move = *march / (walk_speed() * delta_seconds);
            intent.face_movement = true;
        }
        else {
            intent = controller_->decide(delta_seconds);
            if (!debug_flying() && grid && intent.move != glm::vec2{} &&
                companion_order() == CompanionOrder::Follow)
                ai_controller()->steer_follow(intent, collision);
        }
    }
    requested_move_ = intent.move;
    pointing_ = intent.point;
    if (pointing_ || (intent.swing_weapon && !intent.unarmed && main_hand_ &&
                      main_hand_->definition().action() == WeaponAction::DigTerrain)) {
        if (!std::isfinite(intent.point_direction.x) || !std::isfinite(intent.point_direction.y) ||
            !std::isfinite(intent.point_direction.z) || glm::length(intent.point_direction) == 0)
            throw Error("point direction must be finite and nonzero");
        point_direction_ = glm::normalize(intent.point_direction);
    }
    auto const sequence = attack_sequence_;
    if (exhausted_ && intent.gait == Gait::Sprint && !debug_flying())
        intent.gait = Gait::Run;
    bool const drawing = bow_draw_.has_value();
    apply_intent(delta_seconds, intent);
    if (!blocked && controller_ && !debug_flying()) {
        auto const next = std::clamp(crouch_amount_ + (intent.crouch ? 1 : -1) * delta_seconds /
                                                          settings_.crouch_seconds,
                                     0.0F, 1.0F);
        auto const next_prone =
            std::clamp(prone_amount_ + (prone_ ? 1 : -1) * delta_seconds / settings_.prone_seconds,
                       0.0F, 1.0F);
        auto const body = crouched_body(standing_body(), next, next_prone);
        if (body.height <= height() ||
            collision.can_stand(position(), body.half_width, body.height)) {
            crouch_amount_ = next;
            prone_amount_ = next_prone;
        }
    }
    if (sequence != attack_sequence_)
        from_yaw = body_yaw();
    if (timed_motion_ && !debug_flying())
        update_animation_motion(delta_seconds, collision, intent);
    else {
        auto const gait = debug_flying() || (crouch_amount_ == 0 && prone_amount_ == 0)
                              ? intent.gait
                              : Gait::Walk;
        float const speed = gait == Gait::Sprint ? sprint_speed()
                            : gait == Gait::Run  ? run_speed()
                                                 : walk_speed();
        running_ = !preparing_attack() && attack_elapsed_ >= combat::swing_duration &&
                   gait != Gait::Walk && intent.move != glm::vec2{};
        auto velocity = walking_velocity({intent.move.x, 0.0F, intent.move.y}, speed,
                                         intent.face_movement, delta_seconds);
        if (debug_flying()) {
            velocity.y = intent.flight_vertical * speed;
            velocity *= intent.debug_flight_speed;
        }
        else {
            velocity *= glm::mix(glm::mix(1.0F, settings_.crouch_speed_scale, crouch_amount_),
                                 settings_.prone_speed_scale, prone_amount_);
        }
        if (ai && !blocked && !debug_flying() && attack_elapsed_ >= combat::swing_duration &&
            delta_seconds > 0) {
            auto const previous = glm::vec3{velocity_.x, 0, velocity_.z};
            if (intent.remaining_distance) {
                float const gap = *intent.remaining_distance;
                float const limit =
                    std::min(gap / delta_seconds, std::sqrt(2 * settings_.ai_braking * gap));
                float const desired = glm::length(velocity);
                if (desired > limit)
                    velocity *= limit / desired;
            }
            // Limit the vector change so a reversal must shed forward momentum first.
            auto const change = velocity - previous;
            float const acceleration =
                glm::dot(change, previous) < 0 ? settings_.ai_braking : settings_.ai_acceleration;
            float const amount = glm::length(change);
            if (amount > acceleration * delta_seconds)
                velocity = previous + change * (acceleration * delta_seconds / amount);
        }
        motion_.update(delta_seconds, collision, collision_body(), transform_.position, velocity);
        auto const displacement = position() - from;
        float const distance = glm::length(glm::vec2{displacement.x, displacement.z});
        moving_ = distance > 0.0001F;
        horizontal_speed_ = delta_seconds > 0 ? distance / delta_seconds : 0;
        if (ai && !debug_flying())
            running_ = moving_ && horizontal_speed_ > walk_speed() + .25F;
    }
    if (delta_seconds > 0)
        velocity_ = (position() - from) / delta_seconds;
    bool const sprinting = !debug_flying() && intent.gait == Gait::Sprint &&
                           intent.move != glm::vec2{} && moving_ && running_;
    if (sprinting)
        stamina_ = std::max(0.F, stamina_ - delta_seconds / settings_.sprint_seconds);
    else if (!drawing && !bow_draw_)
        stamina_ = std::min(1.F, stamina_ + delta_seconds * settings_.stamina_recovery_per_second);
    if (stamina_ == 0)
        exhausted_ = true;
    else if (stamina_ >= settings_.sprint_resume_fraction)
        exhausted_ = false;
    advance_attack(delta_seconds, blocked, from, from_yaw);
}

void Character::advance_attack(float delta_seconds, bool blocked, glm::vec3 from, float from_yaw)
{
    float const begin = attack_elapsed_;
    auto const attack_delta = delta_seconds * combat::swing_duration / attack_duration_;
    attack_elapsed_ = std::min(preparing_attack_ ? attack_windup() : combat::swing_duration,
                               attack_elapsed_ + attack_delta);
    if (attack_elapsed_ > begin && !blocked && !preparing_attack_ && begin < attack_active_end() &&
        attack_elapsed_ > attack_windup())
        attack_sweep_ =
            AttackSweep{begin, begin + attack_delta, from, position(), from_yaw, body_yaw()};
}

void Character::advance_march(Continent const &continent, glm::vec2 displacement, float dt)
{
    auto const from = position();
    auto const next = glm::vec2{from.x, from.z} + displacement;
    transform_.position = {next.x, Terrain::relief(continent, next), next.y};
    velocity_ = (position() - from) / dt;
    horizontal_speed_ = glm::length(displacement) / dt;
    moving_ = true;
    ambient_requests_blocked_ = true;
    turn_toward(velocity_, dt);
}

void Character::turn_toward(glm::vec3 direction, float delta_seconds)
{
    if (direction.x == 0.0F && direction.z == 0.0F)
        return;
    auto const target = glm::degrees(std::atan2(-direction.x, -direction.z));
    auto const difference = std::remainder(target - body_yaw(), 360.0F);
    auto const step = settings_.turn_degrees_per_second * delta_seconds;
    set_body_yaw(body_yaw() + std::clamp(difference, -step, step));
}

glm::vec3 Character::walking_velocity(glm::vec3 direction, float speed, bool face_movement,
                                      float delta_seconds)
{
    if (!preparing_attack_ && attack_elapsed_ < combat::swing_duration)
        return {};
    direction.y = 0.0F;
    // double avoids overflow when normalizing large but finite input vectors.
    double const length =
        std::hypot(static_cast<double>(direction.x), static_cast<double>(direction.z));
    if (length == 0.0)
        return {};
    direction *= static_cast<float>(1.0 / std::max(length, 1.0));

    if (face_movement)
        turn_toward(direction, delta_seconds);

    if (preparing_attack())
        speed = walk_speed() * settings_.preparation_move_scale;
    return direction * speed;
}

void Character::walk(float delta_seconds, Continent const &continent, glm::vec3 direction,
                     bool running, bool face_movement)
{
    wake();
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        throw Error("invalid character walking time");
    if (!finite(direction))
        throw Error("invalid character walking input");
    move(continent, walking_velocity(direction, running ? run_speed() : walk_speed(), face_movement,
                                     delta_seconds) *
                        delta_seconds);
}

void Character::move(Continent const &continent, glm::vec3 displacement)
{
    wake();
    motion_.move(WorldCollision{continent, {}, {}, terrain_}, collision_body(), transform_.position,
                 displacement);
}

void Character::set_body_yaw(float degrees)
{
    wake();
    if (!std::isfinite(degrees))
        throw Error("character body yaw must be finite");
    transform_.rotation.y = std::remainder(degrees, 360.0F);
}

void Character::set_body_direction(glm::vec3 direction)
{
    if (!finite(direction))
        throw Error("character body direction must be finite");
    if (direction.x == 0.0F && direction.z == 0.0F)
        return;
    set_body_yaw(glm::degrees(std::atan2(-direction.x, -direction.z)));
}

glm::vec3 Character::body_heading() const
{
    return horizontal_direction(body_yaw());
}

void Character::set_look_angles(float yaw_degrees, float pitch_degrees)
{
    wake();
    if (!std::isfinite(yaw_degrees) || !std::isfinite(pitch_degrees))
        throw Error("character look angles must be finite");
    look_yaw_ = std::clamp(yaw_degrees, -85.0F, 85.0F);
    look_pitch_ = std::clamp(pitch_degrees, -89.0F, 89.0F);
}

glm::vec3 Character::look_direction() const
{
    return CharacterPose{*this}.look_direction();
}

glm::vec3 Character::heading() const
{
    return CharacterPose{*this}.heading();
}

glm::vec3 Character::right() const
{
    return CharacterPose{*this}.right();
}

glm::vec3 Character::eye_position() const
{
    // Character-space metres; independent of the source model's origin and units.
    return CharacterPose{*this}.eye_position();
}

CharacterBody const &Character::body() const
{
    return body_;
}

CharacterProportions Character::proportions() const
{
    return proportions_;
}

bool Character::set_proportions(Continent const &continent, CharacterProportions proportions)
{
    wake();
    if (!std::isfinite(proportions.scale) || proportions.scale <= 0 ||
        !std::isfinite(proportions.leg_height_scale) || proportions.leg_height_scale <= 0)
        throw Error("invalid character proportions");
    auto const body = crouched_body(scaled_body(body_, proportions), crouch_amount_, prone_amount_);
    if (!WorldCollision{continent, {}, {}, terrain_}.can_stand(position(), body.half_width,
                                                               body.height))
        return false;
    proportions_ = proportions;
    return true;
}

CharacterBody Character::standing_body() const
{
    return scaled_body(body_, proportions_);
}

CharacterBody Character::collision_body() const
{
    return crouched_body(standing_body(), crouch_amount_, prone_amount_);
}

float Character::crouch_amount() const
{
    return crouch_amount_;
}

float Character::prone_amount() const
{
    return prone_amount_;
}

float Character::half_width() const
{
    return standing_body().half_width;
}

float Character::height() const
{
    return collision_body().height;
}

glm::vec3 Character::position() const
{
    return transform_.position;
}

scene::Transform const &Character::transform() const
{
    return transform_;
}

float Character::body_yaw() const
{
    return transform_.rotation.y;
}

float Character::look_yaw() const
{
    return look_yaw_;
}

float Character::look_pitch() const
{
    return look_pitch_;
}

void Character::request_jump()
{
    wake();
    if (crouch_amount_ == 0 && prone_amount_ == 0 && !prone_)
        motion_.request_jump();
}

bool Character::debug_flying() const
{
    return motion_.debug_flying();
}

float Character::jump_height() const
{
    return motion_.jump_height();
}

bool Character::on_ground() const
{
    return motion_.on_ground();
}

CharacterController *Character::controller()
{
    return controller_;
}

CharacterController const *Character::controller() const
{
    return controller_;
}

AiCharacterController *Character::ai_controller()
{
    wake();
    return ai_controller_;
}

AiCharacterController const *Character::ai_controller() const
{
    return ai_controller_;
}

void Character::set_controller(CharacterController *controller)
{
    wake();
    if (controller)
        controller->possess(*this);
    controller_ = controller;
    ai_controller_ = dynamic_cast<AiCharacterController *>(controller);
}

Interactable *Character::interactable()
{
    return interactable_.get();
}

game::Bag const &Character::bag() const
{
    return bag_;
}

bool Character::equip(game::ResourceDefinition const &resource, Equipment &equipment)
{
    wake();
    if (resource.keyid != equipment.keyid())
        throw Error("equipment definition does not match resource {}", resource.keyid);
    if (dead())
        return false;
    auto const previous = equipment_.find(equipment.type());
    auto candidate = bag_;
    if (!candidate.exchange(&resource, previous == equipment_.end()
                                           ? nullptr
                                           : game::find_resource(previous->second->keyid())))
        return false;
    // Allocate a new slot before committing the inventory.
    equipment_.insert_or_assign(equipment.type(), &equipment);
    bag_ = std::move(candidate);
    return true;
}

bool Character::equip(game::ResourceDefinition const &resource, Weapon &weapon)
{
    wake();
    if (resource.keyid != weapon.definition().keyid())
        throw Error("weapon definition does not match resource {}", resource.keyid);
    if (dead())
        return false;
    if (!bag_.exchange(&resource, main_hand_ ? game::find_resource(main_hand_->definition().keyid())
                                             : nullptr))
        return false;
    bow_release_ = 0;
    main_hand_ = &weapon;
    flashlight_on_ = false;
    attack_sweep_.reset();
    attack_elapsed_ = combat::swing_duration;
    bow_draw_.reset();
    preparing_attack_ = false;
    return true;
}

bool Character::unequip(EquipmentType slot)
{
    wake();
    if (dead())
        return false;
    auto const found = equipment_.find(slot);
    if (found == equipment_.end())
        return false;
    if (!bag_.exchange(nullptr, game::find_resource(found->second->keyid())))
        return false;
    equipment_.erase(found);
    return true;
}

bool Character::unequip_weapon()
{
    wake();
    if (dead() || !main_hand_)
        return false;
    if (!bag_.exchange(nullptr, game::find_resource(main_hand_->definition().keyid())))
        return false;
    bow_release_ = 0;
    main_hand_ = nullptr;
    flashlight_on_ = false;
    attack_sweep_.reset();
    attack_elapsed_ = combat::swing_duration;
    bow_draw_.reset();
    preparing_attack_ = false;
    return true;
}

bool Character::flashlight_on() const
{
    return !dead() && flashlight_on_ && main_hand_ &&
           main_hand_->definition().action() == WeaponAction::ToggleLight;
}

void Character::set_flashlight_on(bool on)
{
    wake();
    flashlight_on_ = on;
}

void Character::set_detained(bool value)
{
    wake();
    if (value && !detained_) {
        bow_draw_.reset();
        preparing_attack_ = false;
        attack_elapsed_ = combat::swing_duration;
        attack_sweep_.reset();
    }
    detained_ = value;
}

void Character::adjust_morale(float delta, float discipline)
{
    wake();
    morale_ = std::clamp(morale_ + delta, 0.F, 1.F);
    routing_ = combat::routing(routing_, morale_, discipline);
}

void Character::take_damage(float amount, bool stagger)
{
    wake();
    if (!std::isfinite(amount) || amount < 0)
        throw Error("damage must be finite and nonnegative");
    if (dead() || amount == 0)
        return;
    auto const previous_health = health();
    health_lost_ += std::min(amount, previous_health);
    adjust_morale(-std::min(amount, previous_health) / max_health() * (1.F - .5F * courage_));
    bow_release_ = 0;
    ++hit_sequence_;
    reaction_time_ = stagger ? 0 : reaction_limit();
    attack_elapsed_ = combat::swing_duration;
    bow_draw_.reset();
    preparing_attack_ = false;
    attack_sweep_.reset();
    spdlog::debug("[combat] character={} damage={} health={}/{} hit_sequence={}", id().value,
                  previous_health - health(), health(), max_health(), hit_sequence_);
    if (dead())
        spdlog::info("[character] died id={} name={}", id().value, name());
}

game::Bag &Character::bag()
{
    wake();
    return bag_;
}

std::uint64_t Character::nod_sequence() const
{
    return nod_sequence_;
}

glm::vec3 Character::point_direction() const
{
    return point_direction_;
}

bool Character::pointing() const
{
    return pointing_;
}

float Character::attack_phase() const
{
    if (attack_elapsed_ >= combat::swing_duration)
        return 2;
    if (attack_elapsed_ < attack_windup())
        return attack_elapsed_ / attack_windup() - 1;
    if (attack_elapsed_ < attack_active_end())
        return (attack_elapsed_ - attack_windup()) / (attack_active_end() - attack_windup());
    return 1 +
           (attack_elapsed_ - attack_active_end()) / (combat::swing_duration - attack_active_end());
}

std::uint64_t Character::attack_sequence() const
{
    return attack_sequence_;
}

CharacterId Character::id() const
{
    return CharacterId{keyid_};
}

} // namespace lc1

namespace lc1 {
bool Character::dead() const
{
    return health() == 0;
}

bool Character::reacting_to_hit() const
{
    auto const duration =
        animation_motion_ ? (*animation_motion_)[CharacterAnimation::HitReact].duration : 0;
    return reaction_time_ < (duration > 0 ? duration : combat::hit_duration);
}

float Character::reaction_limit() const
{
    if (!animation_motion_)
        return combat::death_duration;
    auto const &profile = *animation_motion_;
    auto const death = profile[CharacterAnimation::Death].duration;
    if (dead() && death > 0)
        return death;
    return std::max(combat::death_duration, profile[CharacterAnimation::HitReact].duration);
}

float Character::reaction_time() const
{
    return reaction_time_;
}

std::uint64_t Character::hit_sequence() const
{
    return hit_sequence_;
}

std::optional<bool> Character::take_shovel_stroke()
{
    if (!attack_sweep_ || !shovel_fill_ || dead())
        return std::nullopt;
    return std::exchange(shovel_fill_, std::nullopt);
}

std::optional<GroundBounds> Character::attack_bounds() const
{
    if (!attack_sweep_ || dead())
        return std::nullopt;
    auto const &sweep = *attack_sweep_;
    auto const max_sample_padding =
        (sweep_sample_metres + attack_property_.range * glm::radians(sweep_sample_degrees)) * 0.5F;
    auto const margin = attack_property_.range + blade_radius + max_sample_padding;
    glm::vec2 const from{sweep.from.x, sweep.from.z}, to{sweep.to.x, sweep.to.z};
    return GroundBounds{glm::min(from, to) - margin, glm::max(from, to) + margin};
}

std::span<CharacterId const>
Character::resolve_attack(std::span<Character *const> targets, Continent const &continent,
                          std::span<Tree> trees, std::span<OreNode> ore_nodes,
                          std::function<void(Character &, float)> const &on_hit)
{
    auto const *weapon = unarmed_attack_ ? nullptr : main_hand_;
    auto const pending = std::exchange(attack_sweep_, std::nullopt);
    if (weapon && weapon->definition().action() == WeaponAction::DigTerrain)
        return {};
    if (!pending || dead())
        return {};
    // A swing has at most one damage event per victim. Once the last
    // eligible body leaves or is hit, skip the remaining samples. Recheck
    // each tick so a new arrival can still enter the same swing.
    if ((!weapon || weapon->definition().action() == WeaponAction::MeleeAttack) &&
        std::ranges::none_of(targets, [&](auto const *target) {
            return target != this && !target->dead() &&
                   !std::ranges::contains(attack_victims_, target->id());
        }))
        return {};
    auto const previous_hits = attack_victims_.size();
    auto const &sweep = *pending;
    float const windup = attack_windup();
    float const active_end = attack_active_end();
    float const start = std::max(sweep.begin, windup);
    float const finish = std::min(sweep.end, active_end);
    float const first = (start - sweep.begin) / (sweep.end - sweep.begin);
    float const last = (finish - sweep.begin) / (sweep.end - sweep.begin);
    float const yaw_delta = std::remainder(sweep.to_yaw - sweep.from_yaw, 360.0F);
    // Subdivide the complete active interval, including ticks spanning the whole attack.
    // Expand by the maximum half-step travel so a fast blade cannot pass between samples.
    float const angle =
        (finish - start) * ((attack_direction_ == AttackDirection::Overhead ? 205.0F : 150.0F) /
                            (active_end - windup)) +
        std::abs(yaw_delta) * (last - first);
    bool const ground_chop = weapon && weapon->definition().action() == WeaponAction::ChopTree &&
                             attack_direction_ == AttackDirection::Overhead;
    float const travel =
        glm::length(sweep.to - sweep.from) * (last - first) +
        (ground_chop ? combat::axe_lowering(height(), (finish - start) / (active_end - windup))
                     : 0);
    auto const steps = static_cast<std::size_t>(std::max(
        1.0F, std::ceil(std::max(angle / sweep_sample_degrees, travel / sweep_sample_metres))));
    float const radius = blade_radius + (travel + attack_property_.range * glm::radians(angle)) /
                                            (2.0F * static_cast<float>(steps));
    WorldCollision const collision{continent, trees, ore_nodes, terrain_};
    // A stationary thrust extends monotonically from a fixed grip. Its
    // terminal segment contains every earlier sample of this tick.
    for (std::size_t step = sweep.fixed_thrust ? steps : 0; step <= steps; ++step) {
        float const progress = static_cast<float>(step) / static_cast<float>(steps);
        float const time = glm::mix(start, finish, progress);
        float const alpha = glm::mix(first, last, progress);
        auto const origin =
            glm::mix(sweep.from, sweep.to, alpha) +
            glm::vec3{0,
                      height() * combat::grip_height_scale -
                          (ground_chop ? combat::axe_lowering(height(), (time - windup) /
                                                                            (active_end - windup))
                                       : 0),
                      0};
        auto const heading = horizontal_direction(sweep.from_yaw + yaw_delta * alpha);
        auto const blade =
            combat::blade_endpoint(attack_direction_, (time - windup) / (active_end - windup));
        auto const right = glm::cross(heading, glm::vec3{0, 1, 0});
        auto const tip =
            origin + attack_property_.range *
                         (right * blade.x + glm::vec3{0, blade.y, 0} - heading * blade.z);
        if (weapon && weapon->definition().action() == WeaponAction::ChopTree) {
            for (auto &tree : trees) {
                if (std::ranges::contains(attack_trees_, tree.keyid))
                    continue;
                bool const standing = tree.instance.cuts < tree.definition.cuts_required;
                bool const horizontal = attack_direction_ == AttackDirection::Left ||
                                        attack_direction_ == AttackDirection::Right;
                if (standing && horizontal) {
                    auto const extent =
                        glm::vec3{tree.definition.trunk_radius, 0, tree.definition.trunk_radius};
                    auto const hit = segment_box_fraction(
                        origin, tip, tree.position() - extent - glm::vec3{radius},
                        tree.position() + extent + glm::vec3{0, 2, 0} + glm::vec3{radius});
                    if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit),
                                                          radius, tree.keyid))
                        continue;
                    attack_trees_.push_back(tree.keyid);
                    ++tree.instance.cuts;
                }
                else if (tree.fallen() && tree.instance.pruned.value() && !tree.segmented() &&
                         attack_direction_ == AttackDirection::Overhead) {
                    std::optional<float> nearest;
                    unsigned section = 0;
                    for (unsigned i = 0; i < 3; ++i) {
                        if (tree.section_detached(i))
                            continue;
                        auto const box = tree.section_bounds(i);
                        auto const hit = segment_box_fraction(
                            origin, tip, box.min - glm::vec3{radius}, box.max + glm::vec3{radius});
                        if (hit && (!nearest || *hit < *nearest)) {
                            nearest = hit;
                            section = i;
                        }
                    }
                    if (!nearest ||
                        collision.segment_blocked(origin, glm::mix(origin, tip, *nearest), radius,
                                                  tree.keyid))
                        continue;
                    tree.instance.detached.value()[section] = true;
                    attack_trees_.push_back(tree.keyid);
                }
            }
        }
        if (weapon && weapon->definition().action() == WeaponAction::MineOre) {
            for (auto &node : ore_nodes) {
                if (!node.instance.remaining || std::ranges::contains(attack_ores_, node.keyid))
                    continue;
                auto const extent = glm::vec3{node.definition.radius, 0, node.definition.radius};
                auto const hit = segment_box_fraction(
                    origin, tip, node.position() - extent - glm::vec3{radius},
                    node.position() + extent + glm::vec3{0, node.definition.height, 0} +
                        glm::vec3{radius});
                if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit), radius,
                                                      0, node.keyid))
                    continue;
                attack_ores_.push_back(node.keyid);
                auto point = glm::mix(origin, tip, *hit);
                point.y = collision.ground_height({point.x, point.z}).value_or(node.position().y);
                auto const index = node.instance.produced++;
                node.instance.drop_positions.value()[index] = std::array{point.x, point.y, point.z};
                node.instance.drops[index] = true;
                --node.instance.remaining;
            }
        }
        for (auto *target : targets) {
            // A commanded spear thrust passes between allied shields.
            if (weapon && weapon->definition().keyid() == game::spear.keyid &&
                attack_direction_ == AttackDirection::Thrust && party_ &&
                target->party() == party_ && ai_controller() && ai_controller()->engaged())
                continue;
            if (target == this || target->dead() ||
                std::ranges::contains(attack_victims_, target->id()))
                continue;
            auto const feet = target->position();
            auto const extent = glm::vec3{target->half_width(), 0, target->half_width()};
            auto const hit = segment_box_fraction(
                origin, tip, feet - extent - glm::vec3{radius},
                feet + extent + glm::vec3{0, target->height(), 0} + glm::vec3{radius});
            if (!hit || collision.segment_blocked(origin, glm::mix(origin, tip, *hit), radius))
                continue;
            attack_victims_.push_back(target->id());
            if (target->blocks_with_shield(position()))
                continue;
            if (on_hit)
                on_hit(*target, attack_property_.attack);
            else
                target->take_damage(attack_property_.attack);
        }
    }
    return std::span{attack_victims_}.subspan(previous_hits);
}

std::string const &Character::name() const
{
    return name_;
}

Gender Character::gender() const
{
    return gender_;
}

int Character::age() const
{
    return age_;
}

Party *Character::party() const
{
    return party_;
}

CharacterLevel Character::level() const
{
    return level_;
}

std::map<EquipmentType, Equipment *> const &Character::equipment() const
{
    return equipment_;
}

bool Character::blocks_with_shield(glm::vec3 source) const
{
    if (!equipment_.contains(EquipmentType::Shield) || dead() || reacting_to_hit() ||
        preparing_attack() || attack_progress() < 1)
        return false;
    auto const *ai = ai_controller();
    auto delta = source - position();
    delta.y = 0;
    return glm::dot(body_heading(), delta) >
           glm::length(delta) * (ai && ai->guarding() ? .42F : .78F);
}

Weapon *Character::main_hand() const
{
    return main_hand_;
}

ModelConfig const &Character::model_config() const
{
    return *model_;
}

std::shared_ptr<ModelConfig const> const &Character::shared_model_config() const
{
    return model_;
}

std::optional<AnimationMotion> const &Character::animation_motion() const
{
    return animation_motion_;
}

float Character::health_lost() const
{
    return health_lost_;
}

float Character::base_walk_speed() const
{
    return base_walk_speed_;
}

float Character::run_speed_bonus() const
{
    return run_speed_bonus_;
}

float Character::max_health() const
{
    return level_.max_health();
}

float Character::health() const
{
    return max_health() - health_lost_;
}

float Character::strenth() const
{
    return 0.1F * static_cast<float>(level_.value());
}

float Character::agility() const
{
    return level_.agility();
}

float Character::walk_speed() const
{
    return base_walk_speed_;
}

float Character::run_speed() const
{
    return (walk_speed() + run_speed_bonus_) * level_.pace_multiplier();
}

float Character::sprint_speed() const
{
    return (walk_speed() + run_speed_bonus_ + 2.2F) * level_.pace_multiplier();
}
} // namespace lc1
