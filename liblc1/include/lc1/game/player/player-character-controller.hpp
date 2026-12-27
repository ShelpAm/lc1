#pragma once
#include "lc1/game/party/formation.hpp"
#include "lc1/game/world/construction.hpp"

#include "lc1/game/world/relations.hpp"

#include "lc1/game/actions.hpp"
#include "lc1/game/character/character-controller.hpp"
#include "lc1/game/character/character-id.hpp"
#include "lc1/game/character/character-pose.hpp"
#include "lc1/game/character/character-proportions.hpp"

#include <glm/glm.hpp>

#include <optional>

namespace lc1 {

class Character;

enum class ViewMode : std::uint8_t {
    Oblique,
    FirstPerson,
    ThirdPerson,
};

// One local player's frame input, prepared before character updates.
struct PlayerCharacterInput {
    glm::vec2 look_delta{};
    bool keyboard_enabled = false;
    bool mouse_enabled = false;
    ViewMode mode = ViewMode::Oblique;
    bool view_changed = false;
    std::optional<glm::vec2> restored_first_person_angles{};
    glm::vec3 view_heading{0, 0, -1};

    void merge_previous(PlayerCharacterInput const &previous);
    CharacterIntent movement_intent(CharacterPose const &pose, glm::vec2 movement) const;
    CharacterIntent preview(CharacterPose &pose, glm::vec2 movement) const;
};

struct ProportionsRequest {
    CharacterId character;
    CharacterProportions proportions;
};

// Device-independent input copied into the simulation at a tick boundary.
struct PlayerControls {
    PlayerCharacterInput view{};
    glm::vec2 movement{};
    Gait gait = Gait::Run;
    bool crouch = false;
    bool toggle_prone = false;
    bool toggle_debug_flight = false;
    float debug_flight_speed = 1;
    float flight_vertical = 0;
    bool jump = false;
    bool swing_weapon = false;
    bool secondary_pressed = false;
    bool secondary_held = false;
    bool hold_attack = false;
    bool release_attack = false;
    bool cancel_attack =
        false; // Discard pending edges when UI takes the mouse before the next tick.
    bool point = false;
    glm::vec3 point_direction{0, 0, -1};
    bool nod = false;
    bool interact = false;
    bool advance_dialog = false;
    int response_index = -1;
    std::optional<ProportionsRequest> proportions{};
    std::optional<SocialRequest> social{};
    std::vector<FormationRequest> formation_orders{};
    std::optional<BuildInput> build{};

    // A merged tick retains its first deliberate button motion independently of camera yaw.
    std::optional<glm::vec2> action_delta{};
    glm::vec2 action_motion() const;
    void merge_previous(PlayerControls const &previous);
};

// Turns player actions into a CharacterIntent. It owns device-to-action mapping, mouse
// look and the choice between camera-relative and body-relative movement. It does not
// know whether the character may move, sprint or jump: Character applies those rules.
// Camera lock, recenter and view switching stay in PlayerView because they change the
// camera rather than the character.
class PlayerCharacterController : public CharacterController {
  public:
    static constexpr float look_sensitivity = 0.05F;
    // Required input borrow, owned by the simulation and updated before each tick.
    explicit PlayerCharacterController(PlayerControls const &input);

    static PlayerControls read_input(GameInputRouter const &input,
                                     PlayerCharacterInput const &frame, bool walking = false);

    CharacterIntent decide(float delta_seconds) override;

    // Pure resolution for both direct views. `restored_angles` supplies the remembered
    // absolute yaw/pitch after a view switch; std::nullopt derives them from the character.
    static CharacterIntent direct(CharacterPose const &character, glm::vec2 movement,
                                  glm::vec2 look_delta,
                                  std::optional<glm::vec2> restored_angles = {});
    // WASD in the horizontal camera basis; the body turns toward the requested movement.
    static CharacterIntent oblique(glm::vec2 movement, glm::vec3 view_heading);

  private:
    PlayerControls const *input_;
    // An unselected guard defaults to high until the first deliberate mouse movement.
    std::optional<GuardDirection> guard_direction_;
};

} // namespace lc1
