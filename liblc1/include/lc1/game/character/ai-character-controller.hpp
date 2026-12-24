#pragma once
#include "lc1/game/ai/context.hpp"
#include "lc1/game/character/character-controller.hpp"
#include "lc1/game/party/companion-order.hpp"
#include <optional>

namespace lc1 {
// Common combat, dialog and party-order handling. Subclasses supply autonomous behavior.
class AiCharacterController : public CharacterController {
  public:
    // The shared context must outlive this controller.
    explicit AiCharacterController(AiContext const &context) : context_(&context) {}

    AiCharacterController(AiContext &&) = delete;

    CharacterIntent decide(float delta_seconds) final;

    CharacterId preferred_target(double time) const
    {
        return time < focus_until_ ? focus_ : CharacterId{};
    }

    static constexpr float sidearm_distance = 2.8F;
    void set_order(CompanionOrder order);

    void resume_behavior() { order_.reset(); }

    virtual bool patrolling() const;
    std::optional<CompanionOrder> companion_order() const;

  protected:
    virtual CharacterIntent decide_behavior(float delta_seconds) = 0;
    bool autonomous() const;

  private:
    struct CombatPlan {
        std::optional<CharacterIntent> action;
        std::uint32_t equip{};
        bool in_formation{};
        std::optional<CombatPressure> pressure{};
    };

    CombatPlan combat(float dt, FormationDirective const *directive);
    std::optional<CharacterIntent> aim_bow(Character const &target, Weapon const &weapon,
                                           bool lob) const;
    CharacterIntent companion_update(float delta_seconds, Character const &character,
                                     FormationDirective const *directive);
    void steer_follow(CharacterIntent &intent, WorldCollision const &collision, bool in_formation);
    AiContext const *context_;
    // No order runs the subclass behavior. Explicit None discards it and stays idle.
    std::optional<CompanionOrder> order_;
    double focus_until_{};
    CharacterId focus_{};
    float passing_side_ = 0;
    float follow_gap_ = 0;
};
} // namespace lc1
