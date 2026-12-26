#pragma once

#include "lc1/game/character/combat.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/model-state.hpp"

#include <array>
#include <string_view>

namespace lc1 {

struct CharacterBody;

// Layer over the sampled pose. Restore the saved locals before sampling the next frame.
void apply_archery(scene::ModelState &pose, float draw, float release, glm::vec3 aim,
                   std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved);
void apply_punch(scene::ModelState &pose, AttackDirection direction, float phase,
                 std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved);
void apply_guard(scene::ModelState &pose, float weight,
                 std::vector<std::pair<std::size_t, scene::NodeTransform>> &saved);

// Per-instance Remiel presentation state; does not affect gameplay or shared clips.
class RemielMotion {
  public:
    explicit RemielMotion(scene::ModelDefinition const &model);
    void restore(scene::ModelState &pose);
    void update(scene::ModelState &pose, glm::mat4 const &world, float delta_seconds, bool idle,
                bool dead, bool pointing, glm::vec3 point_direction, float prone_amount);

  private:
    struct Spring {
        std::size_t node;
        std::optional<std::size_t> auxiliary;
        glm::vec3 previous_anchor{};
        glm::vec3 previous_velocity{};
        glm::vec3 offset{};
        glm::vec3 velocity{};
    };

    std::vector<Spring> springs_;
    std::vector<scene::NodeTransform> base_pose_;
    std::vector<scene::NodeTransform> displayed_pose_;
    std::optional<std::size_t> head_;
    std::optional<std::size_t> torso_;
    std::vector<std::pair<std::size_t, glm::vec3>> pointing_pose_;
    std::vector<std::pair<std::size_t, std::size_t>> pointing_chain_;
    float time_ = 0;
    bool initialized_ = false;
};

// Remiel lower-body vertical stretch; call on the current unmodified animation pose.
void apply_remiel_leg_height(scene::ModelState &pose, float scale, float prone_amount);
// CPU-only placeholder content, shared by the game and rendering tests.
scene::ModelDefinition::Source make_resident_model(std::string_view role);
scene::ModelDefinition::Source make_character_model(CharacterBody const &body);
scene::ModelDefinition::Source make_flashlight_model();
scene::ModelDefinition::Source make_torch_model();
scene::ModelDefinition::Source make_inventory_model(std::string_view name);
// Visual-only rigid recoil (0.3 s) and forward fall (0.6 s, final pose held).
glm::mat4 character_reaction_transform(bool dead, float elapsed, CharacterBody const &body);

} // namespace lc1
