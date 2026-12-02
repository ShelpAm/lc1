#pragma once

#include "lc1/game/character/animation-motion.hpp"
#include "lc1/game/character/bag.hpp"
#include "lc1/game/character/character-body.hpp"
#include "lc1/game/character/character-controller.hpp"
#include "lc1/game/character/character-id.hpp"
#include "lc1/game/character/character-intent.hpp"
#include "lc1/game/character/character-level.hpp"
#include "lc1/game/character/character-proportions.hpp"
#include "lc1/game/character/combat.hpp"
#include "lc1/game/character/equipment.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/party/companion-order.hpp"
#include "lc1/game/physics/character-motion.hpp"
#include "lc1/scene/transform.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lc1 {

class AiCharacterController;

class Continent;
class Equipment;
class Faction;
class Interactable;
class Party;
class Weapon;
struct EquipmentProperty;

enum class CharacterStatus : std::uint8_t {
    Alive,
    Injured,
    Dead,
    Captive,
};

// Construction values only; Character takes ownership and exposes gameplay operations.
struct CharacterInit {
    std::uint32_t keyid;
    std::string name;
    bool sex;
    int age;
    Party *party;
    CharacterLevel level;

    std::map<EquipmentType, Equipment *> equipment;
    Weapon *main_hand = nullptr;
    ModelConfig model;

    std::optional<AnimationMotion> animation_motion;
    float attack_animation_duration = 0; // Resolved from CPU animation data during world assembly.
    float health_lost = 0;
    float base_walk_speed = 4.5F;
    float run_speed_bonus = 4.5F;
};

// One upright, ground-level character, independent of input devices and cameras.
// transform_ is the sole world pose; its origin is at the character's feet.
class Character {
  public:
    Character(Continent const &continent, scene::Transform transform, CharacterInit config,
              CharacterBody body = {}, CharacterMotionSettings motion_settings = {},
              float crouch_amount = 0, CharacterProportions proportions = {});

    Character(Character const &) = delete;
    Character &operator=(Character const &) = delete;
    Character(Character &&) = delete;
    Character &operator=(Character &&) = delete;
    ~Character();

    std::string const &name() const;
    bool sex() const;
    int age() const;
    Party *party() const;
    CharacterLevel level() const;
    std::map<EquipmentType, Equipment *> const &equipment() const;
    Weapon *main_hand() const;
    ModelConfig const &model() const;

    std::shared_ptr<ModelConfig const> const &model_definition() const { return model_; }

    std::optional<AnimationMotion> const &animation_motion() const;
    float attack_animation_duration() const;
    float health_lost() const;
    float base_walk_speed() const;
    float run_speed_bonus() const;
    float max_health() const;
    float health() const;
    float strenth() const;
    float agility() const;
    float walk_speed() const;
    float run_speed() const;
    CharacterId id() const;

    std::uint64_t attack_sequence() const;

    bool pointing() const;
    glm::vec3 point_direction() const;

    std::uint64_t nod_sequence() const;

    CharacterBody const &body() const;
    CharacterBody standing_body() const;
    CharacterBody collision_body() const;
    CharacterProportions proportions() const;
    // Returns false without changing proportions when the resized body cannot fit.
    bool set_proportions(Continent const &continent, CharacterProportions proportions);
    float crouch_amount() const;
    float prone_amount() const;

    float half_width() const;

    float height() const;

    glm::vec3 position() const;

    scene::Transform const &transform() const;

    void move(Continent const &continent, glm::vec3 displacement);
    void walk(float delta_seconds, Continent const &continent, glm::vec3 direction, bool running,
              bool face_movement = true);

    // Right-handed degrees about +Y. Zero faces -Z, independently of asset correction.
    float body_yaw() const;

    void set_body_yaw(float degrees);
    void set_body_direction(glm::vec3 direction);
    glm::vec3 body_heading() const;

    // Relative to the body: positive yaw turns left, positive pitch looks up.
    // These are look targets, not a skeleton pose. Yaw/pitch are limited to +/-85/89.
    float look_yaw() const;

    float look_pitch() const;

    void set_look_angles(float yaw_degrees, float pitch_degrees);
    glm::vec3 look_direction() const;
    glm::vec3 heading() const; // Horizontal look direction, without pitch.
    glm::vec3 right() const;
    glm::vec3 eye_position() const;

    void request_jump();

    bool on_ground() const;
    float jump_height() const;
    bool debug_flying() const;

    float attack_progress() const { return attack_elapsed_ / combat::swing_duration; }

    bool running() const { return running_; }

    bool moving() const { return moving_; }

    std::optional<TimedCharacterAnimation> timed_animation() const;

    // Resolves the installed controller once, then applies character rules and physics.
    // A character without a controller receives an empty intent.
    void update(float delta_seconds, Continent const &continent);

    // Ambient dialog requests are accepted only while standing still, grounded and not
    // asking to jump or sprint. This rule belongs to the character, so a player and an AI
    // companion follow the same one.
    bool accepts_ambient_requests() const;

    // The current controller's persistent companion order, or None when the controller is
    // a patrol/non-companion controller.
    CompanionOrder companion_order() const;

    CharacterController *controller();
    CharacterController const *controller() const;
    AiCharacterController *ai_controller();
    AiCharacterController const *ai_controller() const;
    // Borrows controller; it must remain alive while attached. nullptr detaches.
    void set_controller(CharacterController *controller);

    Interactable *interactable();
    void set_interactable(std::unique_ptr<Interactable> interactable);

    std::uint32_t faction() const;

    game::Bag &bag();
    game::Bag const &bag() const;

    // Definitions borrow the world's immutable tables, which outlive this character.
    bool equip(game::Resource const &resource, Equipment &equipment);
    bool equip(game::Resource const &resource, Weapon &weapon);
    bool unequip(EquipmentType slot);
    bool unequip_weapon();

    bool flashlight_on() const;
    void set_flashlight_on(bool on);

    void take_damage(float amount);
    bool dead() const;
    bool reacting_to_hit() const;
    float reaction_time() const;
    std::uint64_t hit_sequence() const;

    // Called once after all characters move; consumes this tick's melee sweep.
    void resolve_attack(std::span<Character *const> targets, Continent const &continent);
    std::optional<glm::vec2> attack_x_bounds() const;

  private:
    // Resolves the requested actions before physics. Called only by update().
    void apply_intent(float delta_seconds, CharacterIntent const &intent);
    void turn_toward(glm::vec3 direction, float delta_seconds);
    glm::vec3 walking_velocity(glm::vec3 direction, bool running, bool face_movement,
                               float delta_seconds);
    float reaction_limit() const;

    float attack_windup() const
    {
        return animation_motion_ ? animation_motion_->attack_start : combat::windup;
    }

    float attack_active_end() const
    {
        return animation_motion_ ? animation_motion_->attack_end : combat::active_end;
    }

    void update_animation_motion(float delta_seconds, Continent const &continent,
                                 CharacterIntent const &intent);

    friend class MeleeWeapon;
    friend class Flashlight;
    void begin_melee_attack(WeaponProperty property);
    void toggle_flashlight();

    // Party updates both sides of membership together during recruitment.
    friend class Party;

    std::uint64_t attack_sequence_ = 0;
    std::uint64_t nod_sequence_ = 0;

    std::uint32_t keyid_;
    std::string name_;
    bool sex_;
    int age_;
    Party *party_;
    CharacterLevel level_;
    std::map<EquipmentType, Equipment *> equipment_;
    Weapon *main_hand_;
    std::shared_ptr<ModelConfig const> model_;
    std::optional<AnimationMotion> animation_motion_;
    float attack_animation_duration_;
    float health_lost_;
    float base_walk_speed_;
    float run_speed_bonus_;
    CharacterBody body_;
    CharacterProportions proportions_;
    float crouch_amount_ = 0;
    float prone_amount_ = 0;
    bool prone_ = false;
    game::Bag bag_;

    bool flashlight_on_ = false;
    float look_yaw_ = 0.0F;
    float look_pitch_ = 0.0F;
    scene::Transform transform_;
    CharacterMotion motion_;
    CharacterController *controller_ = nullptr;
    std::unique_ptr<Interactable> interactable_;

    bool ambient_requests_blocked_ = false;
    bool pointing_ = false;
    glm::vec3 point_direction_{0, 0, -1};
    bool running_ = false;
    bool moving_ = false;
    std::optional<TimedCharacterAnimation> timed_motion_;
    glm::vec3 animation_move_direction_{};
    float animation_turn_start_ = 0;
    float weapon_attack_cooldown_ = 0;
    float attack_elapsed_ = combat::swing_duration; // Normalized to the default hit timeline.
    float attack_duration_ = combat::swing_duration;
    float reaction_time_ = combat::death_duration;
    std::uint64_t hit_sequence_ = 0;
    WeaponProperty attack_property_{};
    std::vector<CharacterId> attack_victims_;

    struct AttackSweep {
        float begin;
        float end;
        glm::vec3 from;
        glm::vec3 to;
        float from_yaw;
        float to_yaw;
    };

    std::optional<AttackSweep> attack_sweep_;
};

} // namespace lc1
