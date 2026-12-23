#pragma once
#include "lc1/game/party/service.hpp"

#include "lc1/game/simulation-settings.hpp"

#include "lc1/game/world/ore-node.hpp"
#include "lc1/game/world/tree.hpp"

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
#include "lc1/game/character/gender.hpp"
#include "lc1/game/character/weapon.hpp"
#include "lc1/game/party/companion-order.hpp"
#include "lc1/game/physics/character-motion.hpp"
#include "lc1/game/physics/world-collision.hpp"
#include "lc1/scene/transform.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace lc1 {

class AiCharacterController;

class Continent;
struct GroundBounds;
class CharacterGrid;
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
    std::uint32_t keyid{};
    std::string name{};
    Gender gender{};
    int age{};
    Party *party{};
    CharacterLevel level{};
    unsigned archery = 0;
    Recruitment recruitment{};
    std::uint32_t renown = 0;
    CombatBehavior combat_behavior = CombatBehavior::Defensive;
    float courage = .5F, morale = 1.F;
    bool routing = false;

    std::map<EquipmentType, Equipment *> equipment{};
    Weapon *main_hand = nullptr;
    ModelConfig model{};

    std::optional<AnimationMotion> animation_motion{};
    ControlStyle control_style = ControlStyle::Combat;
    float health_lost = 0;
    float base_walk_speed = 1.4F;
    float run_speed_bonus = 1.4F;
    CharacterSettings settings{};
    float attack_recovery{};
    std::optional<MeleeProgress> thrust{};
    float hit_reaction{};
};

class Terrain;

// One upright, ground-level character, independent of input devices and cameras.
// transform_ is the sole world pose; its origin is at the character's feet.
class Character {
  public:
    float companion_stop_distance() const { return settings_.companion_stop_distance; }

    Character(Continent const &continent, scene::Transform transform, CharacterInit config,
              CharacterBody body = {}, CharacterMotionSettings motion_settings = {},
              float crouch_amount = 0, CharacterProportions proportions = {},
              Terrain const *terrain = nullptr);

    Character(Character const &) = delete;
    Character &operator=(Character const &) = delete;
    Character(Character &&) = delete;
    Character &operator=(Character &&) = delete;
    ~Character();

    std::string const &name() const;
    Gender gender() const;
    int age() const;
    Party *party() const;

    CombatBehavior combat_behavior() const { return combat_behavior_; }

    float courage() const { return courage_; }

    float morale() const { return morale_; }

    bool routing() const { return routing_; }

    void adjust_morale(float delta, float discipline = 0);

    float unarmed_reach() const { return settings_.unarmed_reach; }

    CharacterLevel level() const;

    Recruitment const &recruitment() const { return recruitment_; }

    std::uint32_t renown() const { return renown_; }

    std::map<EquipmentType, Equipment *> const &equipment() const;
    Weapon *main_hand() const;
    bool blocks_with_shield(glm::vec3 source) const;
    ModelConfig const &model_config() const;

    std::shared_ptr<ModelConfig const> const &shared_model_config() const;

    std::optional<AnimationMotion> const &animation_motion() const;

    ControlStyle control_style() const { return control_style_; }

    float health_lost() const;
    float base_walk_speed() const;
    float run_speed_bonus() const;
    float max_health() const;
    float health() const;
    float strenth() const;
    float agility() const;
    float walk_speed() const;
    float run_speed() const;
    float sprint_speed() const;
    CharacterId id() const;

    std::uint64_t attack_sequence() const;

    AttackDirection attack_direction() const { return attack_direction_; }

    bool preparing_attack() const { return preparing_attack_ || bow_draw_.has_value(); }

    std::optional<float> bow_draw() const { return bow_draw_; }

    glm::vec3 bow_aim() const { return bow_aim_; }

    unsigned archery() const { return archery_; }

    void practice_archery()
    {
        wake();
        if (archery_ < 100)
            ++archery_;
    }

    float stamina() const { return stamina_; }

    float bow_release() const { return bow_release_; }

    glm::vec2 requested_move() const { return requested_move_; }

    glm::vec3 velocity() const { return velocity_; }

    std::uint32_t ammunition() const;

    void prefer_ammo(std::uint32_t id) { preferred_ammo_ = id; }

    std::optional<Arrow> take_arrow() { return std::exchange(shot_, std::nullopt); }

    // -1..0 windup, 0..1 active, 1..2 recovery.
    float attack_phase() const;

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
              bool face_movement);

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

    bool jump_pending() const { return motion_.jump_pending(); }

    float jump_height() const;
    bool debug_flying() const;

    // Only for a pre-cleared march corridor without external contacts.
    void advance_march(Continent const &continent, glm::vec2 displacement, float dt);

    std::optional<MeleeProgress> melee_progress() const;
    float remaining_reaction() const;

    float attack_recovery() const { return weapon_attack_cooldown_; }

    float attack_progress() const { return attack_elapsed_ / combat::swing_duration; }

    bool running() const { return running_; }

    float horizontal_speed() const { return horizontal_speed_; }

    bool moving() const { return moving_; }

    std::optional<TimedCharacterAnimation> timed_animation() const;

    // Resolves the installed controller once, then applies character rules and physics.
    // A character without a controller receives an empty intent.
    void update(float delta_seconds, Continent const &continent, std::span<Tree const> trees = {},
                std::span<OreNode const> ores = {}, CharacterGrid const *grid = nullptr,
                bool distant = false, std::optional<glm::vec2> march = {});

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
    bool equip(game::ResourceDefinition const &resource, Equipment &equipment);
    bool equip(game::ResourceDefinition const &resource, Weapon &weapon);
    bool unequip(EquipmentType slot);
    bool unequip_weapon();

    bool flashlight_on() const;
    void set_flashlight_on(bool on);

    void set_detained(bool value);

    bool detained() const { return detained_; }

    void take_damage(float amount, bool stagger = true);
    bool dead() const;
    bool reacting_to_hit() const;
    float reaction_time() const;
    std::uint64_t hit_sequence() const;

    // Called once after all characters move; consumes this tick's melee sweep.
    // Newly hit IDs borrow the current swing until the next update or resolution.
    std::span<CharacterId const>
    resolve_attack(std::span<Character *const> targets, Continent const &continent,
                   std::span<Tree> trees = {}, std::span<OreNode> ore_nodes = {},
                   std::function<void(Character &, float)> const &on_hit = {});
    std::optional<GroundBounds> attack_bounds() const;
    std::optional<bool> take_shovel_stroke();

  private:
    // Resolves the requested actions before physics. Called only by update().
    void apply_intent(float delta_seconds, CharacterIntent const &intent);
    void turn_toward(glm::vec3 direction, float delta_seconds);
    glm::vec3 walking_velocity(glm::vec3 direction, float speed, bool face_movement,
                               float delta_seconds);
    void advance_attack(float delta_seconds, bool blocked, glm::vec3 from, float from_yaw);
    float reaction_limit() const;

    float attack_windup() const
    {
        return animation_motion_ ? animation_motion_->attack_start : combat::windup;
    }

    float attack_active_end() const
    {
        return animation_motion_ ? animation_motion_->attack_end : combat::active_end;
    }

    void update_animation_motion(float delta_seconds, WorldCollision const &collision,
                                 CharacterIntent const &intent);

    friend class RangedWeapon;
    friend class MeleeWeapon;
    friend class Axe;
    friend class Pickaxe;
    friend class Shovel;
    friend class Flashlight;
    void begin_melee_attack(WeaponProperty property);
    void toggle_flashlight();

    // Party updates both sides of membership together during recruitment.
    friend class Party;
    friend class GameWorld;
    // Only isolated idle actors are registered. The non-moving GameWorld owns
    // this queue and drains it before dispatching any simulation workers.
    std::vector<std::size_t> *wake_queue_{};
    std::size_t sleep_slot_{};
    void wake();

    bool detained_ = false;

    std::uint64_t attack_sequence_ = 0;
    AttackDirection attack_direction_ = AttackDirection::Overhead;
    bool attack_direction_locked_ = false;
    bool preparing_attack_ = false;
    std::optional<float> bow_draw_;
    bool exhausted_ = false;
    float stamina_ = 1, draw_seconds_ = 0, bow_release_ = 0;
    glm::vec2 requested_move_{};
    glm::vec3 velocity_{};
    std::uint32_t preferred_ammo_ = 12;

    glm::vec3 bow_aim_{0, 0, -1};
    std::uint64_t shots_ = 0;
    std::optional<Arrow> shot_;
    std::optional<bool> shovel_fill_;
    std::uint64_t nod_sequence_ = 0;

    std::uint32_t keyid_;
    std::string name_;
    Gender gender_;
    int age_;
    Party *party_;
    CharacterLevel level_;
    unsigned archery_;
    Recruitment recruitment_;
    std::uint32_t renown_;
    CombatBehavior combat_behavior_;
    float courage_, morale_;
    bool routing_;
    std::map<EquipmentType, Equipment *> equipment_;
    Weapon *main_hand_;
    std::shared_ptr<ModelConfig const> model_;
    std::optional<AnimationMotion> animation_motion_;
    ControlStyle control_style_;
    float health_lost_;
    CharacterSettings settings_;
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
    Terrain const *terrain_; // Optional; the world owns it and outlives the character.
    CharacterMotion motion_;
    CharacterController *controller_ = nullptr;
    // Optional AI view of the same controller, borrowed until the next binding.
    AiCharacterController *ai_controller_ = nullptr;
    std::unique_ptr<Interactable> interactable_;

    bool ambient_requests_blocked_ = false;
    bool pointing_ = false;
    glm::vec3 point_direction_{0, 0, -1};
    bool running_ = false;
    float horizontal_speed_ = 0;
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
    bool unarmed_attack_ = false;
    std::vector<CharacterId> attack_victims_;

    struct AttackSweep {
        float begin;
        float end;
        glm::vec3 from;
        glm::vec3 to;
        float from_yaw;
        float to_yaw;
        bool fixed_thrust{};
    };

    std::optional<AttackSweep> attack_sweep_;
    std::vector<std::uint32_t> attack_trees_;
    std::vector<std::uint32_t> attack_ores_;
};

} // namespace lc1
