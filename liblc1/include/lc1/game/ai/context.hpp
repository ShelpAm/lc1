#pragma once

#include "lc1/game/character/character-intent.hpp"
#include "lc1/game/character/character-lookup.hpp"
#include "lc1/game/party/formation.hpp"
#include <span>
#include <utility>
#include <vector>

namespace lc1 {
class DialogSystem;
class GameWorld;
class Party;
class Weapon;
class WorldCollision;

struct GuardDuty {
    CharacterIntent intent;
    CharacterId target{};
    bool tower{}, withdraw{};
};

// Reservations are local to the decision pass. Later attackers see earlier
// commitments in stable character order, never their resulting movement.
struct Attackers {
    unsigned count{};
    glm::vec3 approach{};
};

struct NeighbourSpacing {
    float nearest;
    glm::vec2 separation;
};

struct FormationDirective {
    CharacterId member;
    Formation const *group;
    Character const *enemy;
    glm::vec2 leader;
    FormationGoal goal{};
    std::optional<NeighbourSpacing> neighbours{};
    bool recall{};
    float error{};
    // Shared by this formation until the end of the serial decision pass.
    Attackers *approaches{};
};

struct Contact {
    Character const *actor;
    glm::vec3 position;
    int row;
    bool counts_for_morale;
    bool reacting;
    bool captive;
    Attackers attackers{};
};

struct Candidate {
    Contact *contact;
    float distance;
    bool support;
    bool personal;
    float cost{};

    float utility_cost(CharacterId preferred) const;
    static bool worse(Candidate const &a, Candidate const &b);
};

struct Observation {
    Character const *retaliate{};
    Contact *shooter{};
    Character const *hazard{};
    float danger_distance = 6.F;
    bool nearby_ally{};
    unsigned allies{};
    std::span<Party const *const> opposition{};
    std::span<Candidate> candidates{};
};

// One stable binding per simulation. Perception reads the static collision
// view. Only serial follow steering queries the mutable body grid.
class AiContext {
  public:
    AiContext(DialogSystem const &dialogs, CharacterLookup characters)
        : dialogs(&dialogs), lookup_(std::move(characters))
    {
    }

    explicit AiContext(GameWorld &world);

    DialogSystem const *const dialogs;

    Character const &character(CharacterId id) const { return lookup_(id); }

    float const gravity{};

    WorldCollision const *collision() const { return collision_; }

    WorldCollision const *steering() const { return steering_; }

    double time() const { return time_; }

    GuardDuty const *guard_duty(CharacterId id) const;
    glm::vec2 player_move(CharacterId id) const;
    Character const *greeting_listener(Character const &speaker) const;
    FormationDirective const *order(CharacterId id) const;

    // Borrowed for this actor's serial decide() only.
    Observation observe() const { return observation_; }

    bool arrest(Character const &actor, Character const &other) const;
    bool dueling(Character const &actor, Character const &other) const;
    Weapon const *weapon(unsigned id) const;
    Weapon const *sidearm(Character const &actor) const;
    Character const &nearest_enemy(Character const &actor, FormationDirective const &order) const;
    bool clear_shot(Character const &actor, Character const &target, glm::vec3 launch, float flight,
                    bool lob) const;

  private:
    // Present in a world simulation. Standalone controllers only use dialog and roster.
    CharacterLookup const lookup_;
    GameWorld const *world_{};
    friend class GameWorld;
    // World-owned views are bound only during active decisions.
    WorldCollision const *collision_{};
    WorldCollision const *steering_{};
    double time_{};
    Observation observation_{};
    std::vector<std::pair<CharacterId, glm::vec2>> player_moves_;
    std::vector<FormationDirective> orders_;
};

namespace ai {
void rank_targets(Character const &actor, Observation &view, FormationDirective const *order,
                  CharacterId preferred, WorldCollision const &collision);
}
} // namespace lc1
