#pragma once
#include "lc1/game/character/archery.hpp"
#include "lc1/game/character/condition.hpp"
#include "lc1/game/character/health.hpp"
#include "lc1/game/character/loadout.hpp"
#include "lc1/game/character/melee-attack.hpp"
#include "lc1/game/party/service.hpp"
#include "lc1/game/physics/hitbox.hpp"

#include "lc1/game/simulation-settings.hpp"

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
#include "lc1/scene/transform.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace lc1 {

class AiCharacterController;

class Continent;
class WorldCollision;
struct Tree;
struct OreNode;
class CharacterGrid;
struct PlayerMotion;
glm::vec3 horizontal_direction(float degrees);
glm::vec3 walking_direction(glm::vec3 direction);
float turn_yaw(float yaw, glm::vec3 direction, float max_degrees);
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

    Loadout::Slots equipment{};
    Weapon *main_hand = nullptr;
    std::uint32_t stowed_bow{};
    ModelConfig model{};

    std::optional<AnimationMotion> animation_motion{};
    ControlStyle control_style = ControlStyle::Combat;
    float health_lost = 0;
    float base_walk_speed = 1.4F;
    float run_speed_bonus = 1.4F;
    // Unscaled stride relative to the reference gait. Omit for fixed ground speeds.
    std::optional<float> stride_scale{};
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

    Party *party() const { return party_; }

    CombatBehavior combat_behavior() const { return combat_behavior_; }

    Morale const &morale() const { return morale_; }

    Stamina const &stamina() const { return stamina_; }

    Health::Reading health() const { return health_.read(level_.max_health()); }

    Posture const &posture() const { return posture_; }

    Archery const &archery() const { return archery_; }

    MeleeAttack const &melee() const { return melee_; }

    Loadout const &loadout() const { return loadout_; }

    void adjust_morale(float delta, float discipline = 0);

    float unarmed_reach() const { return settings_.unarmed_reach; }

    CharacterLevel level() const;

    Recruitment const &recruitment() const { return recruitment_; }

    std::uint32_t renown() const { return renown_; }

    std::optional<GuardDirection> guard() const { return can_block() ? guard_ : std::nullopt; }

    bool blocks_melee(glm::vec3 source, AttackDirection attack) const;
    bool blocks_arrow(glm::vec3 source) const;
    ModelConfig const &model_config() const;

    std::shared_ptr<ModelConfig const> const &shared_model_config() const;

    std::optional<AnimationMotion> const &animation_motion() const;

    ControlStyle control_style() const { return control_style_; }

    Hitbox hitbox() const;

    Fall const &fall() const { return fall_; }

    float base_walk_speed() const;
    float run_speed_bonus() const;

    std::optional<float> stride_scale() const { return stride_scale_; }

    float strenth() const;
    float agility() const;
    float walk_speed() const;
    float run_speed() const;
    float sprint_speed() const;

    float sprint_range() const { return sprint_speed() * settings_.sprint_seconds; }

    PlayerMotion player_motion() const;

    CharacterId id() const { return CharacterId{keyid_}; }

    bool preparing_attack() const { return melee_.preparing() || archery_.draw().has_value(); }

    void practice_archery()
    {
        wake();
        archery_.practice();
    }

    glm::vec3 velocity() const { return velocity_; }

    std::uint32_t ammunition() const { return archery_.ammunition(bag_); }

    void prefer_ammo(std::uint32_t id)
    {
        wake();
        archery_.prefer(id);
    }

    std::optional<Arrow> take_arrow() { return archery_.take_arrow(); }

    bool pointing() const;
    glm::vec3 point_direction() const;

    std::uint64_t nod_sequence() const;

    CharacterBody const &body() const;
    CharacterBody standing_body() const;
    CharacterBody collision_body() const;
    CharacterProportions proportions() const;
    // Returns false without changing proportions when the resized body cannot fit.
    bool set_proportions(Continent const &continent, CharacterProportions proportions);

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

    bool jump_pending() const { return (mounted_ ? mounted_->motion : motion_).jump_pending(); }

    float jump_height() const;
    bool debug_flying() const;

    // Only for a pre-cleared march corridor without external contacts.
    void advance_march(Continent const &continent, glm::vec2 displacement, float dt);

    std::optional<MeleeProgress> melee_checkpoint() const;
    float remaining_reaction() const;

    float attack_recovery() const { return weapon_attack_cooldown_; }

    bool running() const { return running_; }

    float horizontal_speed() const { return horizontal_speed_; }

    bool moving() const { return moving_; }

    std::optional<TimedCharacterAnimation> timed_animation() const;

    CharacterIntent decide(float delta_seconds);
    void execute(CharacterIntent intent, float delta_seconds, Continent const &continent,
                 std::span<Tree const> trees = {}, std::span<OreNode const> ores = {},
                 CharacterGrid const *grid = nullptr, bool distant = false,
                 std::optional<glm::vec2> march = {});

    // Single-character simulations have no other decisions to wait for.
    void update(float delta_seconds, Continent const &continent, std::span<Tree const> trees = {},
                std::span<OreNode const> ores = {})
    {
        execute(decide(delta_seconds), delta_seconds, continent, trees, ores);
    }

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
    bool equip(game::ResourceDefinition const &resource, Weapon &weapon,
               WeaponChange change = WeaponChange::Manual);
    bool unequip(EquipmentType slot);
    bool unequip_weapon();

    bool flashlight_on() const;
    void set_flashlight_on(bool on);

    void set_detained(bool value);

    bool detained() const { return detained_; }

    bool wounded() const { return wounded_; }

    bool incapacitated() const { return detained_ || wounded_ || fall_.remaining > 0; }

    bool can_act() const { return !dead() && !incapacitated(); }

    void take_damage(float amount, bool stagger = true);
    bool dead() const;
    bool reacting_to_hit() const;

    bool engaged() const { return engaged_; }

    bool in_formation() const { return in_formation_; }

    float reaction_time() const;
    std::uint64_t hit_sequence() const;

    // World resolution consumes these after all characters have moved.
    std::optional<MeleeSweep> take_melee_sweep() { return melee_.take_sweep(); }

    std::optional<bool> take_shovel_stroke() { return melee_.take_shovel_stroke(); }

  private:
    // Resolves the requested actions before physics. Called only by execute().
    void apply_intent(float delta_seconds, CharacterIntent const &intent);
    void turn_toward(glm::vec3 direction, float delta_seconds);
    float stride_speed_multiplier() const;
    std::optional<float> walking_speed(float speed) const;
    glm::vec3 walking_velocity(glm::vec3 direction, float speed, bool face_movement,
                               float delta_seconds);
    float reaction_limit() const;
    bool can_block() const;
    bool covers_front(glm::vec3 source, bool shield) const;
    void interrupt_attack();
    void set_wounded(bool value);
    void recover(float remaining_loss);
    bool loot(game::ResourceDefinition const &resource);
    void set_fall(Fall fall);
    void begin_draw();

    bool uses_animation_motion() const;
    AnimationMotionState::Limits animation_motion_limits() const;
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

    bool wounded_ = false;
    // Non-owning. GameWorld keeps mounted motion nodes stable until dismount.
    MountMotion *mounted_ = nullptr;
    Fall fall_{};
    bool detained_ = false;
    std::optional<GuardDirection> guard_{};
    bool engaged_{}, in_formation_{};

    glm::vec3 velocity_{};
    std::uint64_t nod_sequence_ = 0;

    std::uint32_t keyid_;
    std::string name_;
    Gender gender_;
    int age_;
    Party *party_;
    CharacterLevel level_;
    Recruitment recruitment_;
    std::uint32_t renown_;
    CombatBehavior combat_behavior_;
    std::shared_ptr<ModelConfig const> model_;
    // The roster may select a portrait while saves retain the authored outfit.
    std::shared_ptr<ModelConfig const> presentation_model_;
    std::optional<AnimationMotion> animation_motion_;
    ControlStyle control_style_;
    Health health_;
    Morale morale_;
    Stamina stamina_;
    Posture posture_;
    Loadout loadout_;
    MeleeAttack melee_;
    Archery archery_;
    CharacterSettings settings_;
    float base_walk_speed_;
    float run_speed_bonus_;
    std::optional<float> stride_scale_;
    CharacterBody body_;
    CharacterProportions proportions_;
    game::Bag bag_;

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
    std::optional<AnimationMotionState> timed_motion_;
    float weapon_attack_cooldown_ = 0;
    float reaction_time_ = combat::death_duration;
    std::uint64_t hit_sequence_ = 0;
};

} // namespace lc1
