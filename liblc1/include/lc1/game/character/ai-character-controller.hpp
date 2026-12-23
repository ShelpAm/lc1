#pragma once
#include "lc1/game/party/formation.hpp"

#include "lc1/game/character/character-controller.hpp"
#include "lc1/game/character/character-lookup.hpp"
#include "lc1/game/party/companion-order.hpp"

#include <optional>

namespace lc1 {
class DialogSystem;
class WorldCollision;
enum class CombatResponse { Fight, Flee, Arrest, Support };

struct MeleeContext {
    float training{};
    // Direction from the first attacker to the target and number already committed.
    glm::vec3 approach{};
    unsigned attackers{};
    bool hold_position{};
    bool nearby_ally{};
};

// Common dialog and party-order handling; subclasses supply autonomous NPC decisions.
class AiCharacterController : public CharacterController {
  public:
    explicit AiCharacterController(DialogSystem const &dialogs, CharacterLookup characters);

    CharacterIntent const *stationary_strike() const
    {
        return combat_intent_ && !goal_ && combat_intent_->swing_weapon &&
                       combat_intent_->attack_direction == AttackDirection::Thrust &&
                       combat_intent_->move == glm::vec2{}
                   ? &*combat_intent_
                   : nullptr;
    }

    bool engaged() const { return combat_intent_.has_value(); }

    void disengage()
    {
        combat_intent_.reset();
        goal_.reset();
        unformed_step_.reset();
    }

    void follow_unformed(glm::vec2 step) { unformed_step_ = step; }

    void position_in_formation(FormationGoal goal)
    {
        goal_ = goal;
        combat_intent_.reset();
    }

    void fight_in_place(FormationGoal goal)
    {
        goal_ = goal;
        combat_intent_->move = {};
        combat_intent_->crouch = goal.kneel;
    }

    bool in_formation() const { return goal_.has_value(); }

    bool guarding() const { return goal_ && goal_->guard; }

    void draw_bow(glm::vec3 aim, float lob_fraction, glm::vec2 retreat);
    std::uint32_t stowed_bow = 0;
    void engage(Character const &target, CombatResponse response, WorldCollision const &collision,
                Gait pursuit = Gait::Run, MeleeContext context = {});

    CharacterId preferred_target(double now) const
    {
        return now < focus_until_ ? focus_ : CharacterId{};
    }

    void remember_target(CharacterId id, double now)
    {
        focus_ = id;
        focus_until_ = now + .8;
    }

    void steer_follow(CharacterIntent &intent, WorldCollision const &collision);
    void set_order(CompanionOrder order);

    void resume_behavior() { order_.reset(); }

    CharacterIntent decide(float delta_seconds) final;
    virtual bool patrolling() const;
    std::optional<CompanionOrder> companion_order() const;

  protected:
    virtual CharacterIntent decide_behavior(float delta_seconds) = 0;
    bool autonomous() const;

  private:
    CharacterIntent companion_update(float delta_seconds, Character const &character);
    // Required read-only borrow; dialogs must outlive this controller.
    DialogSystem const *dialogs_;
    CharacterLookup characters_;
    // No order runs the subclass behavior. Explicit None discards it and stays idle.
    std::optional<CompanionOrder> order_;
    std::optional<CharacterIntent> combat_intent_;
    std::optional<FormationGoal> goal_;
    double focus_until_{};
    CharacterId focus_{};
    float passing_side_ = 0;
    std::optional<glm::vec2> unformed_step_;
    float follow_gap_ = 0;
};
} // namespace lc1
