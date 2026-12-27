#include "lc1/game/character/character.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/player/player-motion.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/terrain/terrain.hpp"
#include "lc1/game/world/interactable.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lc1 {
namespace {
bool finite(glm::vec2 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

glm::vec3 horizontal_direction(float degrees)
{
    float const angle = glm::radians(degrees);
    return {-std::sin(angle), 0.0F, -std::cos(angle)};
}

void CharacterIntent::limit_directional_movement()
{
    if (face_movement || move == glm::vec2{} || (!body_yaw && !body_direction))
        return;
    auto const facing = body_yaw ? horizontal_direction(*body_yaw) : *body_direction;
    glm::vec2 const front{facing.x, facing.z};
    if (front == glm::vec2{})
        return;
    auto const length = glm::length(move);
    float const forward = glm::dot(move / length, glm::normalize(front));
    // Leave room for rounding when camera-relative strafing is transformed to world space.
    if (gait == Gait::Sprint && forward <= .001F)
        gait = Gait::Run;
    // AI combat manoeuvres need their existing retreat speed for dodging and spacing.
    float const backward = engaged ? .65F : .5F;
    float const limit = std::lerp(.8F, forward < 0 ? backward : 1.F, std::abs(forward));
    // An AI tracking a moving slot may already be requesting less than this limit.
    if (length > limit)
        move *= limit / length;
}

Character::Character(Continent const &continent, scene::Transform transform, CharacterInit config,
                     CharacterBody body, CharacterMotionSettings motion_settings,
                     float crouch_amount, CharacterProportions proportions, Terrain const *terrain)
    : keyid_(config.keyid), name_(std::move(config.name)), gender_(config.gender), age_(config.age),
      party_(config.party), level_(config.level), recruitment_(config.recruitment),
      renown_(config.renown), combat_behavior_(config.combat_behavior),
      model_(std::make_shared<ModelConfig const>(std::move(config.model))),
      animation_motion_(std::move(config.animation_motion)), control_style_(config.control_style),
      health_{config.health_lost}, morale_(config.courage, config.morale, config.routing),
      posture_(crouch_amount),
      loadout_(std::move(config.equipment), config.main_hand, config.stowed_bow),
      melee_(animation_motion_), archery_(config.archery), settings_(config.settings),
      base_walk_speed_(config.base_walk_speed), run_speed_bonus_(config.run_speed_bonus),
      stride_scale_(config.stride_scale), body_(body), proportions_(proportions),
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
    auto const &path = model_->path.value();
    if (path.starts_with(resident_prefix) && path != "builtin:resident/horse" &&
        path.find('/', resident_prefix.size()) == std::string::npos) {
        // Resolve once for the roster. Never change the save's path or allocate per tick.
        auto const base = gender_ == Gender::Female ? portraits_per_gender : 0U;
        unsigned const variant = age_ >= 55 ? 5 : age_ >= 40 ? 3 + keyid_ % 2 : keyid_ % 3;
        auto appearance = std::make_shared<ModelConfig>(*model_);
        appearance->path.value() += "/" + std::to_string(base + variant);
        presentation_model_ = std::move(appearance);
    }
    if (!level_.allows_health_loss(health_.lost))
        throw Error("invalid character health");
    if (!std::isfinite(base_walk_speed_) || base_walk_speed_ < 0 ||
        !std::isfinite(run_speed_bonus_) || run_speed_bonus_ < 0)
        throw Error("character movement speeds must be finite and nonnegative");
    if (stride_scale_ && (!std::isfinite(*stride_scale_) || *stride_scale_ <= 0))
        throw Error("character stride scale must be finite and positive");
    set_body_yaw(transform_.rotation.y);
    weapon_attack_cooldown_ = config.attack_recovery;
    if (animation_motion_) {
        timed_motion_.emplace();
        reaction_time_ = reaction_limit();
    }
    if (config.hit_reaction > 0)
        reaction_time_ = std::max(0.F, reaction_limit() - config.hit_reaction);
    if (config.thrust) {
        auto property = config.thrust->unarmed ? WeaponProperty{.attack = settings_.unarmed_damage,
                                                                .range = settings_.unarmed_reach}
                                               : loadout_.main_hand()->definition().property();
        melee_.restore(*config.thrust, property);
    }
}

std::optional<MeleeProgress> Character::melee_checkpoint() const
{
    auto weapon = loadout_.main_hand();
    if (timed_motion_ ||
        (!melee_.unarmed() && weapon && weapon->definition().action() != WeaponAction::MeleeAttack))
        return {};
    return melee_.checkpoint();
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
        posture_.toggle_prone();

    ambient_requests_blocked_ = posture_.wants_prone() || posture_.prone() > 0 || intent.jump ||
                                intent.gait == Gait::Sprint || intent.crouch ||
                                posture_.crouch() > 0 || intent.move != glm::vec2{};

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

    archery_.tick(delta_seconds);
    weapon_attack_cooldown_ = std::max(0.F, weapon_attack_cooldown_ - delta_seconds);
    if (auto recovery = melee_.update_preparation(intent, settings_.attack_cooldown_seconds))
        weapon_attack_cooldown_ = *recovery;
    auto weapon = loadout_.main_hand();
    if (intent.swing_weapon) {
        auto const previous = melee_.sequence();
        if (weapon && !intent.unarmed)
            weapon->use(*this);
        else
            begin_melee_attack(
                {.attack = settings_.unarmed_damage, .range = settings_.unarmed_reach});
        if (melee_.sequence() != previous)
            melee_.prepare(intent, weapon);
    }
    if (archery_.draw()) {
        if (auto recovery =
                archery_.update(delta_seconds, intent, weapon->definition(), bag_, stamina_, id(),
                                eye_position(), settings_.attack_cooldown_seconds))
            weapon_attack_cooldown_ = *recovery;
    }

    // Resolve attacks first so attacking and jumping in the same tick cannot bypass the lock.
    if (!debug_flying() && !posture_.wants_prone() && intent.jump && !intent.crouch &&
        !melee_.active())
        request_jump();
}

void Character::begin_melee_attack(WeaponProperty property)
{
    if (weapon_attack_cooldown_ > 0 || melee_.active())
        return;
    weapon_attack_cooldown_ = settings_.attack_cooldown_seconds;
    melee_.begin(property);
}

void Character::begin_draw()
{
    if (!archery_.draw() && weapon_attack_cooldown_ <= 0 && !melee_.active() && ammunition() &&
        stamina_.current() > .08F)
        archery_.begin();
}

void Character::toggle_flashlight()
{
    wake();
    loadout_.set_flashlight(!loadout_.flashlight_on());
}

CompanionOrder Character::companion_order() const
{
    auto const *ai = ai_controller();
    return ai ? ai->companion_order().value_or(CompanionOrder::None) : CompanionOrder::None;
}

bool Character::accepts_ambient_requests() const
{
    return can_act() && !archery_.draw() && !reacting_to_hit() && !melee_.active() && on_ground() &&
           !ambient_requests_blocked_;
}

CharacterIntent Character::decide(float delta_seconds)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0)
        throw Error("invalid character update time");
    if (!controller_ || !can_act())
        return {};
    return controller_->decide(delta_seconds);
}

void Character::execute(CharacterIntent intent, float delta_seconds, Continent const &continent,
                        std::span<Tree const> trees, std::span<OreNode const> ores,
                        CharacterGrid const *grid, bool distant, std::optional<glm::vec2> march)
{
    wake();
    melee_.clear_sweep();
    engaged_ = intent.engaged;
    in_formation_ = intent.in_formation;
    guard_ = can_act() ? intent.guard : std::nullopt;
    if (can_act() && !reacting_to_hit())
        morale_.update(delta_seconds, intent.pressure);
    auto const *ai = ai_controller();
    // During fixed contact the next changes are attack, blade contact and
    // recovery. Keep the live swing timeline, even when a player takes over.
    if (!mounted_ && distant && grid && ai && can_act() && !preparing_attack() &&
        !reacting_to_hit() && !timed_motion_ && !debug_flying() && !moving_ &&
        !posture_.wants_prone() && posture_.upright() && stamina_.current() == 1 &&
        motion_.resting(grid->geometry_revision(), position(), collision_body())) {
        if (engaged_ && !in_formation_ && intent.swing_weapon &&
            intent.attack_direction == AttackDirection::Thrust && intent.move == glm::vec2{} &&
            intent.body_direction && glm::dot(*intent.body_direction, body_heading()) > .999999F) {
            auto const yaw = body_yaw();
            auto const seq = melee_.sequence();
            reaction_time_ = std::min(reaction_limit(), reaction_time_ + delta_seconds);
            if (weapon_attack_cooldown_ > delta_seconds && !melee_.active() &&
                *intent.body_direction == body_heading()) {
                weapon_attack_cooldown_ -= delta_seconds;
                return;
            }
            apply_intent(delta_seconds, intent);
            melee_.advance(delta_seconds, false, position(), position(),
                           seq != melee_.sequence() ? body_yaw() : yaw, body_yaw(), true);
            return;
        }
    }
    bool const travel = distant && !dead() && !reacting_to_hit() && !preparing_attack() &&
                        !melee_.active() && (march || companion_order() == CompanionOrder::None) &&
                        !engaged_ && !in_formation_;
    WorldCollision const collision{continent, trees, ores, terrain_, {}, grid, travel};
    if (!debug_flying() && (mounted_ || !motion_.resting(collision.geometry_revision(), position(),
                                                         collision_body()))) {
        auto body = collision_body();
        transform_.position =
            collision.lift_above_obstacles(position(), body.half_width, body.height);
        if (mounted_)
            mounted_->position = position();
    }
    auto const from = position();
    float from_yaw = body_yaw();
    bool const blocked = !can_act() || reacting_to_hit();
    reaction_time_ = std::min(reaction_limit(), reaction_time_ + delta_seconds);
    if (blocked)
        intent = {};
    else if (march) {
        // The guide's actual collision-limited displacement is known only during execution.
        intent = {.move = *march / (walk_speed() * delta_seconds), .face_movement = true};
    }
    if (mounted_) {
        intent.toggle_debug_flight = false;
        intent.crouch = false;
        intent.toggle_prone = false;
    }
    pointing_ = intent.point;
    if (pointing_ || (intent.swing_weapon && !intent.unarmed && loadout_.main_hand() &&
                      loadout_.main_hand()->definition().action() == WeaponAction::DigTerrain)) {
        if (!std::isfinite(intent.point_direction.x) || !std::isfinite(intent.point_direction.y) ||
            !std::isfinite(intent.point_direction.z) || glm::length(intent.point_direction) == 0)
            throw Error("point direction must be finite and nonzero");
        point_direction_ = glm::normalize(intent.point_direction);
    }
    auto const sequence = melee_.sequence();
    if (stamina_.exhausted() && intent.gait == Gait::Sprint && !debug_flying())
        intent.gait = Gait::Run;
    bool const drawing = archery_.draw().has_value();
    apply_intent(delta_seconds, intent);
    if (!mounted_ && !debug_flying())
        intent.limit_directional_movement();
    if (!blocked && controller_ && !debug_flying()) {
        posture_.update(delta_seconds, intent.crouch, settings_, standing_body(), position(),
                        collision);
    }
    if (sequence != melee_.sequence())
        from_yaw = body_yaw();
    if (uses_animation_motion())
        update_animation_motion(delta_seconds, collision, intent);
    else {
        auto const gait = debug_flying() || posture_.upright() ? intent.gait : Gait::Walk;
        float const speed = gait == Gait::Sprint ? sprint_speed()
                            : gait == Gait::Run  ? run_speed()
                                                 : walk_speed();
        running_ = !preparing_attack() && !melee_.active() && gait != Gait::Walk &&
                   intent.move != glm::vec2{};
        auto velocity = walking_velocity({intent.move.x, 0.0F, intent.move.y}, speed,
                                         intent.face_movement, delta_seconds);
        if (debug_flying()) {
            velocity.y = intent.flight_vertical * speed;
            velocity *= intent.debug_flight_speed;
        }
        else {
            velocity *= posture_.speed_scale(settings_);
        }
        if (ai && !blocked && !debug_flying() && !melee_.active() && delta_seconds > 0) {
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
        if (mounted_) {
            mounted_->motion.update(delta_seconds, collision, collision_body(), mounted_->position,
                                    velocity);
            transform_.position = mounted_->position;
        }
        else {
            if (fall_.remaining > 0) {
                float elapsed = Fall::duration - fall_.remaining;
                velocity = glm::vec3{fall_.vx, 0, fall_.vz} * std::max(0.F, 1.F - elapsed / .45F);
                fall_.remaining = std::max(0.F, fall_.remaining - delta_seconds);
            }
            motion_.update(delta_seconds, collision, collision_body(), transform_.position,
                           velocity);
        }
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
    stamina_.update(delta_seconds, sprinting, drawing || archery_.draw().has_value(), settings_);
    melee_.advance(delta_seconds, blocked, from, position(), from_yaw, body_yaw());
}

void Character::advance_march(Continent const &continent, glm::vec2 displacement, float dt)
{
    auto const from = position();
    morale_.update(dt, std::nullopt);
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
    set_body_yaw(
        turn_yaw(body_yaw(), direction, settings_.turn_degrees_per_second * delta_seconds));
}

float turn_yaw(float yaw, glm::vec3 direction, float max_degrees)
{
    if (direction.x == 0.0F && direction.z == 0.0F)
        return yaw;
    auto const target = glm::degrees(std::atan2(-direction.x, -direction.z));
    auto const difference = std::remainder(target - yaw, 360.0F);
    return yaw + std::clamp(difference, -max_degrees, max_degrees);
}

glm::vec3 walking_direction(glm::vec3 direction)
{
    direction.y = 0.0F;
    // double avoids overflow when normalizing large but finite input vectors.
    double const length =
        std::hypot(static_cast<double>(direction.x), static_cast<double>(direction.z));
    return direction * static_cast<float>(1.0 / std::max(length, 1.0));
}

std::optional<float> Character::walking_speed(float speed) const
{
    if (mounted_)
        return speed * mounted_->pace;
    if (!melee_.preparing() && melee_.active())
        return std::nullopt;
    return preparing_attack() ? walk_speed() * settings_.preparation_move_scale : speed;
}

PlayerMotion Character::player_motion() const
{
    auto const &motion = mounted_ ? mounted_->motion : motion_;
    auto const scale = debug_flying() ? 1.F : posture_.speed_scale(settings_);
    auto speed = [&](float base) {
        if (!posture_.upright() && !debug_flying())
            base = walk_speed();
        return walking_speed(base).value_or(0.F) * scale;
    };
    PlayerMotion result{
        .motion = motion.state(),
        .walk = speed(walk_speed()),
        .run = speed(run_speed()),
        .sprint = speed(stamina_.exhausted() && !debug_flying() ? run_speed() : sprint_speed()),
        .turn_degrees_per_second = settings_.turn_degrees_per_second,
        .can_jump =
            posture_.upright() && !posture_.wants_prone() && !melee_.active() && !debug_flying(),
        .can_act = can_act() && !reacting_to_hit()};
    if (uses_animation_motion() && !melee_.active())
        result.animation = PlayerMotion::Animated{animation_motion_->id, *timed_motion_,
                                                  animation_motion_limits()};
    return result;
}

glm::vec3 Character::walking_velocity(glm::vec3 direction, float speed, bool face_movement,
                                      float delta_seconds)
{
    auto const effective = walking_speed(speed);
    if (!effective)
        return {};
    direction = walking_direction(direction);
    if (face_movement && direction != glm::vec3{})
        turn_toward(direction, delta_seconds);
    return direction * *effective;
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
    auto &motion = mounted_ ? mounted_->motion : motion_;
    motion.move(WorldCollision{continent, {}, {}, terrain_}, collision_body(), transform_.position,
                displacement);
    if (mounted_)
        mounted_->position = position();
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
    if (mounted_)
        return false;
    wake();
    if (!std::isfinite(proportions.scale) || proportions.scale <= 0 ||
        !std::isfinite(proportions.leg_height_scale) || proportions.leg_height_scale <= 0)
        throw Error("invalid character proportions");
    auto const body = posture_.collision_body(body_.scaled(proportions));
    if (!WorldCollision{continent, {}, {}, terrain_}.can_stand(position(), body.half_width,
                                                               body.height))
        return false;
    proportions_ = proportions;
    return true;
}

CharacterBody Character::standing_body() const
{
    auto shape = body_.scaled(proportions_);
    if (mounted_) {
        shape.height += saddle_height;
        shape.eye_height += saddle_height;
        shape.half_width = std::max(.4F, shape.half_width);
    }
    return shape;
}

CharacterBody Character::collision_body() const
{
    return posture_.collision_body(standing_body());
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
    if (posture_.upright() && !posture_.wants_prone())
        (mounted_ ? mounted_->motion : motion_).request_jump();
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
    return (mounted_ ? mounted_->motion : motion_).on_ground();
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
    guard_.reset();
    engaged_ = in_formation_ = false;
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
    return !dead() && loadout_.equip(bag_, resource, equipment);
}

bool Character::equip(game::ResourceDefinition const &resource, Weapon &weapon, WeaponChange change)
{
    wake();
    if (resource.keyid != weapon.definition().keyid())
        throw Error("weapon definition does not match resource {}", resource.keyid);
    if (dead() || !loadout_.equip(bag_, resource, weapon, change))
        return false;
    interrupt_attack();
    return true;
}

bool Character::unequip(EquipmentType slot)
{
    wake();
    return !dead() && loadout_.unequip(bag_, slot);
}

bool Character::unequip_weapon()
{
    wake();
    if (dead() || !loadout_.unequip_weapon(bag_))
        return false;
    interrupt_attack();
    return true;
}

bool Character::flashlight_on() const
{
    return !dead() && loadout_.flashlight_on();
}

void Character::set_flashlight_on(bool on)
{
    wake();
    loadout_.set_flashlight(on);
}

void Character::interrupt_attack()
{
    guard_.reset();
    melee_.interrupt();
    archery_.interrupt();
}

void Character::set_detained(bool value)
{
    if (detained_ == value)
        return;
    wake();
    if (value)
        interrupt_attack();
    detained_ = value;
}

void Character::set_wounded(bool value)
{
    wake();
    if (value)
        interrupt_attack();
    wounded_ = value;
}

void Character::recover(float remaining_loss)
{
    health_.lost = remaining_loss;
    set_wounded(false);
}

bool Character::loot(game::ResourceDefinition const &resource)
{
    wake();
    return bag_.remove(resource, 1) || loadout_.remove_item(resource.keyid);
}

void Character::set_fall(Fall fall)
{
    wake();
    fall_ = fall;
    if (fall.remaining > 0)
        interrupt_attack();
}

void Character::adjust_morale(float delta, float discipline)
{
    wake();
    morale_.adjust(delta, discipline);
}

Hitbox Character::hitbox() const
{
    auto const bottom = mounted_ ? 1.4F : 0.F;
    auto const width = body_.scaled(proportions_).half_width;
    return {position() + glm::vec3{0, (height() + bottom) * .5F, 0},
            {width, (height() - bottom) * .5F, width}};
}

void Character::take_damage(float amount, bool stagger)
{
    wake();
    auto const applied = health_.damage(amount, health().maximum());
    if (applied == 0)
        return;
    morale_.on_damage(applied / health().maximum());
    interrupt_attack();
    ++hit_sequence_;
    reaction_time_ = stagger ? 0 : reaction_limit();
    spdlog::debug("[combat] character={} damage={} health={}/{} hit_sequence={}", id().value,
                  applied, health().current(), health().maximum(), hit_sequence_);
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

} // namespace lc1

namespace lc1 {
bool Character::dead() const
{
    return health().current() == 0;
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

CharacterLevel Character::level() const
{
    return level_;
}

bool Character::can_block() const
{
    return !dead() && !reacting_to_hit() && !melee_.active() && !archery_.draw();
}

bool Character::blocks_melee(glm::vec3 source, AttackDirection attack) const
{
    bool const shield = loadout_.slots().contains(EquipmentType::Shield);
    bool const matched = guard_ ? *guard_ == combat::guard_against(attack) : shield;
    return matched && covers_front(source, shield);
}

bool Character::blocks_arrow(glm::vec3 source) const
{
    return loadout_.slots().contains(EquipmentType::Shield) && covers_front(source, true);
}

bool Character::covers_front(glm::vec3 source, bool shield) const
{
    if (!can_block())
        return false;
    auto delta = source - position();
    delta.y = 0;
    return glm::dot(body_heading(), delta) > glm::length(delta) * (shield && guard_ ? .42F : .78F);
}

ModelConfig const &Character::model_config() const
{
    return *model_;
}

std::shared_ptr<ModelConfig const> const &Character::shared_model_config() const
{
    return presentation_model_ ? presentation_model_ : model_;
}

std::optional<AnimationMotion> const &Character::animation_motion() const
{
    return animation_motion_;
}

float Character::base_walk_speed() const
{
    return base_walk_speed_;
}

float Character::run_speed_bonus() const
{
    return run_speed_bonus_;
}

float Character::strenth() const
{
    return 0.1F * static_cast<float>(level_.value());
}

float Character::agility() const
{
    return level_.agility();
}

float Character::stride_speed_multiplier() const
{
    if (!stride_scale_)
        return 1.F;
    // An eightfold stride takes twice as long, covering four times as much ground per second.
    auto const period =
        std::cbrt(*stride_scale_ * proportions_.scale * proportions_.leg_height_scale);
    return period * period;
}

float Character::walk_speed() const
{
    return base_walk_speed_ * stride_speed_multiplier();
}

float Character::run_speed() const
{
    return (base_walk_speed_ + run_speed_bonus_) * level_.pace_multiplier() *
           stride_speed_multiplier();
}

float Character::sprint_speed() const
{
    return (base_walk_speed_ + run_speed_bonus_ + 2.2F) * level_.pace_multiplier() *
           stride_speed_multiplier();
}
} // namespace lc1
