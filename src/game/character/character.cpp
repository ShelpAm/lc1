#include "lc1/game/character/character.hpp"

#include "lc1/error.hpp"
#include "lc1/game/character/ai-character-controller.hpp"
#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/party/faction.hpp"
#include "lc1/game/party/party.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/game/resources/catalog.hpp"
#include "lc1/game/world/interactable.hpp"

#include <rfl/enums.hpp>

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
                     float crouch_amount, CharacterProportions proportions)
    : keyid_(config.keyid), name_(std::move(config.name)), sex_(config.sex), age_(config.age),
      party_(config.party), level_(config.level), equipment_(std::move(config.equipment)),
      main_hand_(config.main_hand), model_([&] {
          if (config.animation_motion) {
              for (std::size_t slot = 0; slot < config.animation_motion->clips.size(); ++slot) {
                  auto const &clip = config.animation_motion->clips[slot];
                  if (!clip.name.empty())
                      config.model.animation_bindings.value().try_emplace(
                          rfl::enum_to_string(static_cast<CharacterAnimation>(slot)), clip.name);
              }
          }
          return std::make_shared<ModelConfig const>(std::move(config.model));
      }()),
      animation_motion_(std::move(config.animation_motion)),
      attack_animation_duration_(config.attack_animation_duration),
      health_lost_(config.health_lost), base_walk_speed_(config.base_walk_speed),
      run_speed_bonus_(config.run_speed_bonus), body_(body), proportions_(proportions),
      crouch_amount_(crouch_amount), bag_{game::default_bag_capacity}, transform_(transform),
      motion_([&] {
          if (!std::isfinite(body.half_width) || body.half_width <= 0.0F ||
              !std::isfinite(body.height) || body.height <= 0.0F ||
              !std::isfinite(body.eye_height) || body.eye_height < 0.0F ||
              body.eye_height > body.height || !std::isfinite(body.step_height) ||
              body.step_height < 0.0F || !std::isfinite(body.ground_snap_distance) ||
              body.ground_snap_distance < 0.0F)
              fail("invalid character body");
          if (!std::isfinite(crouch_amount) || crouch_amount < 0 || crouch_amount > 1)
              fail("invalid crouch amount");
          if (!std::isfinite(proportions.scale) || proportions.scale <= 0 ||
              !std::isfinite(proportions.leg_height_scale) || proportions.leg_height_scale <= 0)
              fail("invalid character proportions");
          if (transform.rotation.x != 0.0F || transform.rotation.z != 0.0F ||
              transform.scale != glm::vec3{1.0F})
              fail("ground character needs an upright, unscaled world transform");
          auto const collision = collision_body();
          if (!WorldCollision{continent}.can_stand(transform.position, collision.half_width,
                                                   collision.height))
              fail("character spawn is obstructed or outside the continent");
          return CharacterMotion{WorldCollision{continent}, collision_body(), transform_.position,
                                 motion_settings};
      }())
{
    if (!std::isfinite(attack_animation_duration_) || attack_animation_duration_ < 0)
        fail("character attack animation duration must be finite and nonnegative");
    if (!level_.allows_health_loss(health_lost_))
        fail("invalid character health");
    if (!std::isfinite(base_walk_speed_) || base_walk_speed_ < 0 ||
        !std::isfinite(run_speed_bonus_) || run_speed_bonus_ < 0)
        fail("character movement speeds must be finite and nonnegative");
    set_body_yaw(transform_.rotation.y);
    if (animation_motion_) {
        timed_motion_.emplace();
        reaction_time_ = reaction_limit();
    }
}

Character::~Character() = default;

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
    if (!std::isfinite(intent.debug_flight_speed) || intent.debug_flight_speed < 0.1F ||
        intent.debug_flight_speed > 100 || !std::isfinite(intent.flight_vertical) ||
        std::abs(intent.flight_vertical) > 1 || !finite(intent.move) ||
        (intent.body_yaw && !std::isfinite(*intent.body_yaw)) ||
        (intent.body_direction && !finite(*intent.body_direction)) ||
        (intent.look && !finite(*intent.look)))
        fail("invalid character intent");

    if (intent.toggle_debug_flight)
        motion_.set_debug_flying(!debug_flying());

    if (intent.toggle_prone && on_ground() && !debug_flying())
        prone_ = !prone_;

    ambient_requests_blocked_ = prone_ || prone_amount_ > 0 || intent.jump || intent.sprint ||
                                intent.crouch || crouch_amount_ > 0 || intent.move != glm::vec2{};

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

    weapon_attack_cooldown_ = std::max(0.0F, weapon_attack_cooldown_ - delta_seconds);
    if (intent.swing_weapon && main_hand_)
        main_hand_->use(*this);

    // Resolve attacks first so attacking and jumping in the same tick cannot bypass the lock.
    if (!debug_flying() && !prone_ && intent.jump && !intent.crouch &&
        attack_elapsed_ >= combat::swing_duration)
        request_jump();
}

void Character::begin_melee_attack(WeaponProperty property)
{
    if (weapon_attack_cooldown_ > 0 || attack_elapsed_ < combat::swing_duration)
        return;
    weapon_attack_cooldown_ = combat::cooldown;
    ++attack_sequence_;
    attack_elapsed_ = 0;
    attack_duration_ = std::max(attack_animation_duration_, property.attack_duration);
    attack_property_ = property;
    attack_victims_.clear();
}

void Character::toggle_flashlight()
{
    flashlight_on_ = !flashlight_on_;
}

CompanionOrder Character::companion_order() const
{
    auto const *ai = ai_controller();
    return ai ? ai->companion_order().value_or(CompanionOrder::None) : CompanionOrder::None;
}

bool Character::accepts_ambient_requests() const
{
    return !dead() && !reacting_to_hit() && attack_elapsed_ >= combat::swing_duration &&
           on_ground() && !ambient_requests_blocked_;
}

void Character::update(float delta_seconds, Continent const &continent)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0)
        fail("invalid character update time");
    attack_sweep_.reset();
    auto const from = position();
    float from_yaw = body_yaw();
    bool const blocked = dead() || reacting_to_hit();
    reaction_time_ = std::min(reaction_limit(), reaction_time_ + delta_seconds);
    auto const intent =
        !blocked && controller_ ? controller_->decide(delta_seconds) : CharacterIntent{};
    pointing_ = intent.point;
    if (pointing_) {
        if (!std::isfinite(intent.point_direction.x) || !std::isfinite(intent.point_direction.y) ||
            !std::isfinite(intent.point_direction.z) || glm::length(intent.point_direction) == 0)
            fail("point direction must be finite and nonzero");
        point_direction_ = glm::normalize(intent.point_direction);
    }
    auto const sequence = attack_sequence_;
    apply_intent(delta_seconds, intent);
    if (!blocked && controller_ && !debug_flying()) {
        auto const next = std::clamp(
            crouch_amount_ + (intent.crouch ? 1 : -1) * delta_seconds / 0.4F, 0.0F, 1.0F);
        auto const next_prone =
            std::clamp(prone_amount_ + (prone_ ? 1 : -1) * delta_seconds / 0.7F, 0.0F, 1.0F);
        auto const body = crouched_body(standing_body(), next, next_prone);
        if (body.height <= height() ||
            WorldCollision{continent}.can_stand(position(), body.half_width, body.height)) {
            crouch_amount_ = next;
            prone_amount_ = next_prone;
        }
    }
    if (sequence != attack_sequence_)
        from_yaw = body_yaw();
    if (timed_motion_ && !debug_flying())
        update_animation_motion(delta_seconds, continent, intent);
    else {
        bool const sprint =
            intent.sprint && (debug_flying() || (crouch_amount_ == 0 && prone_amount_ == 0));
        running_ =
            attack_elapsed_ >= combat::swing_duration && sprint && intent.move != glm::vec2{};
        auto velocity = walking_velocity({intent.move.x, 0.0F, intent.move.y}, sprint,
                                         intent.face_movement, delta_seconds);
        if (debug_flying()) {
            velocity.y = intent.flight_vertical * (sprint ? run_speed() : walk_speed());
            velocity *= intent.debug_flight_speed;
        }
        else {
            velocity *= glm::mix(glm::mix(1.0F, 0.5F, crouch_amount_), 0.15F, prone_amount_);
        }
        motion_.update(delta_seconds, WorldCollision{continent}, collision_body(),
                       transform_.position, velocity);
        auto const displacement = position() - from;
        moving_ = glm::length(glm::vec2{displacement.x, displacement.z}) > 0.0001F;
    }
    float const begin = attack_elapsed_;
    auto const attack_delta = delta_seconds * combat::swing_duration / attack_duration_;
    attack_elapsed_ = std::min(combat::swing_duration, attack_elapsed_ + attack_delta);
    if (!blocked && begin < attack_active_end() && attack_elapsed_ > attack_windup())
        attack_sweep_ =
            AttackSweep{begin, begin + attack_delta, from, position(), from_yaw, body_yaw()};
}

void Character::turn_toward(glm::vec3 direction, float delta_seconds)
{
    if (direction.x == 0.0F && direction.z == 0.0F)
        return;
    auto const target = glm::degrees(std::atan2(-direction.x, -direction.z));
    auto const difference = std::remainder(target - body_yaw(), 360.0F);
    auto const step = 540.0F * delta_seconds;
    set_body_yaw(body_yaw() + std::clamp(difference, -step, step));
}

glm::vec3 Character::walking_velocity(glm::vec3 direction, bool running, bool face_movement,
                                      float delta_seconds)
{
    if (attack_elapsed_ < combat::swing_duration)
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

    float const speed = running ? run_speed() : walk_speed();
    return direction * speed;
}

void Character::walk(float delta_seconds, Continent const &continent, glm::vec3 direction,
                     bool running, bool face_movement)
{
    if (!std::isfinite(delta_seconds) || delta_seconds < 0.0F)
        fail("invalid character walking time");
    if (!finite(direction))
        fail("invalid character walking input");
    move(continent,
         walking_velocity(direction, running, face_movement, delta_seconds) * delta_seconds);
}

void Character::move(Continent const &continent, glm::vec3 displacement)
{
    motion_.move(WorldCollision{continent}, collision_body(), transform_.position, displacement);
}

void Character::set_body_yaw(float degrees)
{
    if (!std::isfinite(degrees))
        fail("character body yaw must be finite");
    transform_.rotation.y = std::remainder(degrees, 360.0F);
}

void Character::set_body_direction(glm::vec3 direction)
{
    if (!finite(direction))
        fail("character body direction must be finite");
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
    if (!std::isfinite(yaw_degrees) || !std::isfinite(pitch_degrees))
        fail("character look angles must be finite");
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
    if (!std::isfinite(proportions.scale) || proportions.scale <= 0 ||
        !std::isfinite(proportions.leg_height_scale) || proportions.leg_height_scale <= 0)
        fail("invalid character proportions");
    auto const body = crouched_body(scaled_body(body_, proportions), crouch_amount_, prone_amount_);
    if (!WorldCollision{continent}.can_stand(position(), body.half_width, body.height))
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
    return dynamic_cast<AiCharacterController *>(controller_);
}

AiCharacterController const *Character::ai_controller() const
{
    return dynamic_cast<AiCharacterController const *>(controller_);
}

void Character::set_controller(CharacterController *controller)
{
    if (controller)
        controller->possess(*this);
    controller_ = controller;
}

Interactable *Character::interactable()
{
    return interactable_.get();
}

game::Bag const &Character::bag() const
{
    return bag_;
}

bool Character::equip(game::Resource const &resource, Equipment &equipment)
{
    if (resource.keyid != equipment.keyid())
        fail("equipment definition does not match resource {}", resource.keyid);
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

bool Character::equip(game::Resource const &resource, Weapon &weapon)
{
    if (resource.keyid != weapon.keyid())
        fail("weapon definition does not match resource {}", resource.keyid);
    if (dead())
        return false;
    if (!bag_.exchange(&resource, main_hand_ ? game::find_resource(main_hand_->keyid()) : nullptr))
        return false;
    main_hand_ = &weapon;
    flashlight_on_ = false;
    attack_sweep_.reset();
    attack_elapsed_ = combat::swing_duration;
    return true;
}

bool Character::unequip(EquipmentType slot)
{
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
    if (dead() || !main_hand_)
        return false;
    if (!bag_.exchange(nullptr, game::find_resource(main_hand_->keyid())))
        return false;
    main_hand_ = nullptr;
    flashlight_on_ = false;
    attack_sweep_.reset();
    attack_elapsed_ = combat::swing_duration;
    return true;
}

bool Character::flashlight_on() const
{
    return !dead() && flashlight_on_ && main_hand_ &&
           main_hand_->action() == WeaponAction::ToggleLight;
}

void Character::set_flashlight_on(bool on)
{
    flashlight_on_ = on;
}

void Character::take_damage(float amount)
{
    if (!std::isfinite(amount) || amount < 0)
        fail("damage must be finite and nonnegative");
    if (dead() || amount == 0)
        return;
    health_lost_ += std::min(amount, health());
    ++hit_sequence_;
    reaction_time_ = 0;
    attack_elapsed_ = combat::swing_duration;
    attack_sweep_.reset();
}

game::Bag &Character::bag()
{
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

std::optional<glm::vec2> Character::attack_x_bounds() const
{
    if (!attack_sweep_ || dead())
        return std::nullopt;
    auto const &sweep = *attack_sweep_;
    auto const max_sample_padding =
        (sweep_sample_metres + attack_property_.range * glm::radians(sweep_sample_degrees)) * 0.5F;
    auto const margin = attack_property_.range + blade_radius + max_sample_padding;
    return glm::vec2{std::min(sweep.from.x, sweep.to.x) - margin,
                     std::max(sweep.from.x, sweep.to.x) + margin};
}

void Character::resolve_attack(std::span<Character *const> targets, Continent const &continent)
{
    auto const pending = std::exchange(attack_sweep_, std::nullopt);
    if (!pending || dead())
        return;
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
        (finish - start) * (145.0F / (active_end - windup)) + std::abs(yaw_delta) * (last - first);
    float const travel = glm::length(sweep.to - sweep.from) * (last - first);
    auto const steps = static_cast<std::size_t>(std::max(
        1.0F, std::ceil(std::max(angle / sweep_sample_degrees, travel / sweep_sample_metres))));
    float const radius = blade_radius + (travel + attack_property_.range * glm::radians(angle)) /
                                            (2.0F * static_cast<float>(steps));
    WorldCollision const collision{continent};
    for (std::size_t step = 0; step <= steps; ++step) {
        float const progress = static_cast<float>(step) / static_cast<float>(steps);
        float const time = glm::mix(start, finish, progress);
        float const alpha = glm::mix(first, last, progress);
        auto const origin =
            glm::mix(sweep.from, sweep.to, alpha) + glm::vec3{0, height() * (1.05F / 1.8F), 0};
        auto const heading = horizontal_direction(sweep.from_yaw + yaw_delta * alpha);
        // Matches the default Swing's 70 -> -75 degrees and the -45 degree grip.
        float const pitch =
            glm::radians(25.0F - (time - windup) * (145.0F / (active_end - windup)));
        auto const tip = origin + attack_property_.range * (glm::vec3{0, std::cos(pitch), 0} -
                                                            heading * std::sin(pitch));
        for (auto *target : targets) {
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
            target->take_damage(attack_property_.attack);
        }
    }
}

std::string const &Character::name() const
{
    return name_;
}

bool Character::sex() const
{
    return sex_;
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

Weapon *Character::main_hand() const
{
    return main_hand_;
}

ModelConfig const &Character::model() const
{
    return *model_;
}

std::optional<AnimationMotion> const &Character::animation_motion() const
{
    return animation_motion_;
}

float Character::attack_animation_duration() const
{
    return attack_animation_duration_;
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
    return base_walk_speed_ + glm::log(1.0F + agility());
}

float Character::run_speed() const
{
    return walk_speed() + run_speed_bonus_;
}
} // namespace lc1
