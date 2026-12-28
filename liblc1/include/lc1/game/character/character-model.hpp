#pragma once

#include "lc1/game/character/combat.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/scene/model-state.hpp"

#include <array>
#include <filesystem>
#include <string_view>

namespace lc1 {

struct CharacterBody;
class WorldCollision;

using SavedPose = std::vector<std::pair<std::size_t, scene::NodeTransform>>;

struct JointPose {
    glm::vec3 position{};
    glm::quat rotation{1, 0, 0, 0};
};

JointPose joint_in_pose(scene::ModelDefinition const &rig,
                        std::span<scene::NodeTransform const> locals, std::size_t node);

struct HandRig {
    std::size_t shoulder, elbow, wrist;
    std::optional<std::size_t> mount;
    scene::NodeTransform grip;
    glm::quat wrist_adjustment{1, 0, 0, 0};
    SavedPose fingers;

    static std::optional<HandRig> bind(scene::ModelDefinition const &model,
                                       std::optional<std::size_t> right_mount, bool left);
    void close(scene::ModelState &pose, SavedPose &saved) const;

    struct Contact {
        HandRig const *hand; // Required for the duration of reach().
        glm::vec3 position, axis;
        glm::vec3 pole{}; // World elbow direction, or zero to retain the sampled bend.
    };

    // Both inputs and the actual (reach-limited) palm position are in world space.
    // A second contact constrains the same rigid item without changing its aim.
    glm::vec3 reach(scene::ModelState &pose, glm::vec3 handle, glm::vec3 axis, SavedPose &saved,
                    std::optional<Contact> second = {}) const;
};

struct BowGeometry {
    bool crossbow;
    float half, tip;
    glm::vec3 bottom, top;

    glm::vec3 handle() const { return (bottom + top) * .5F; }

    glm::vec3 nock(std::optional<float> draw, float release) const;
};

BowGeometry bow_geometry(std::string_view name);
inline constexpr glm::vec3 shield_handle{0, 0, .103F};

// Store the leading foot in model space. A stationary character can keep a
// staggered stance without changing the authoritative position.
struct GaitStop {
    bool left;
    glm::vec2 ankle;
    glm::vec2 direction;
};

// Model-space binding, independent of character identity, playback and placement.
struct GaitRig {
    struct Leg {
        std::size_t hip, knee, ankle;
        std::optional<std::size_t> toe;
        glm::vec3 rest;
        glm::quat flat;
        glm::vec3 pivot;
    };

    struct Cycle {
        float left_contact = 0;
        float speed = 0;
        float mid_stance = 0;
    };

    std::array<Leg, 2> legs;
    std::size_t pelvis;
    std::optional<std::size_t> spine, neck;
    Cycle walk, sprint;
    std::optional<std::size_t> sprint_clip;

    static std::optional<GaitRig> bind(scene::ModelDefinition const &model,
                                       std::optional<std::size_t> walk = {},
                                       std::optional<std::size_t> sprint = {});

    Cycle const &cycle(std::size_t clip) const { return sprint_clip == clip ? sprint : walk; }

    std::optional<GaitStop> plan_stop(scene::ModelState const &pose, glm::vec2 direction) const;

    // Restore saved locals before sampling the next frame. Travel is in body space
    // (+X right, -Z forward), stride and crouch drop in metres.
    void plant(scene::ModelState &pose, std::array<JointPose, 2> const &feet,
               SavedPose &saved) const;
    void place_feet(scene::ModelState &pose, WorldCollision const &collision,
                    glm::mat4 const &model_to_world, CharacterBody const &body,
                    SavedPose &saved) const;
    void crouch(scene::ModelState &pose, std::size_t clip, float amount, SavedPose &saved) const;
    void apply(scene::ModelState &pose, glm::vec2 direction, float stride, float drop,
               SavedPose &saved) const;
};

// A null gait blends only the sampled locals. Travel is displacement since leaving Idle.
// On release, hold the leading foot until the trailing leg has stepped in.
void blend_gait(scene::ModelState &pose, GaitRig const *gait,
                std::span<scene::NodeTransform const> previous, float progress,
                std::optional<glm::vec2> travel, SavedPose &saved,
                std::optional<GaitStop> stop = {});
void apply_archery(scene::ModelState &pose, bool crossbow, float draw, float release, glm::vec3 aim,
                   SavedPose &saved);
void apply_punch(scene::ModelState &pose, AttackDirection direction, float phase, SavedPose &saved);
void apply_sword_strike(scene::ModelState &pose, AttackDirection direction, float phase,
                        SavedPose &saved);
void apply_guard(scene::ModelState &pose, glm::vec2 axis, float weight, SavedPose &saved);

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
    std::optional<std::size_t> torso_;
    std::vector<std::pair<std::size_t, glm::vec3>> pointing_pose_;
    std::vector<std::pair<std::size_t, std::size_t>> pointing_chain_;
    float time_ = 0;
    bool initialized_ = false;
};

// Remiel lower-body vertical stretch; call on the current unmodified animation pose.
void apply_remiel_leg_height(scene::ModelState &pose, float scale, float prone_amount);
// CPU-only placeholder content, shared by the game and rendering tests.
scene::AnimationClip breathing_idle(std::size_t torso);
scene::ModelDefinition::Source make_resident_model(std::string_view role,
                                                   std::filesystem::path const &asset_root);
scene::ModelDefinition::Source make_character_model(CharacterBody const &body);
scene::ModelDefinition::Source make_flashlight_model();
scene::ModelDefinition::Source make_torch_model();
scene::ModelDefinition::Source make_inventory_model(std::string_view name);
// Visual-only rigid recoil (0.3 s) and forward fall (0.6 s, final pose held).
glm::mat4 character_reaction_transform(bool dead, float elapsed, CharacterBody const &body);

} // namespace lc1
