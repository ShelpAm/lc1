#pragma once

#include "lc1/game/character/character-controller.hpp"
#include "lc1/game/character/character-lookup.hpp"
#include "lc1/game/party/companion-order.hpp"

#include <optional>

namespace lc1 {
class DialogSystem;

// Common dialog and party-order handling; subclasses supply autonomous NPC decisions.
class AiCharacterController : public CharacterController {
  public:
    explicit AiCharacterController(DialogSystem const &dialogs, CharacterLookup characters);
    void set_order(CompanionOrder order);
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
};
} // namespace lc1
