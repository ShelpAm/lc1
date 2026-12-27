#pragma once

#include "lc1/game/character/character-model.hpp"
#include "lc1/game/world/item-presentation.hpp"
#include "lc1/game/world/particle-system.hpp"
#include "lc1/game/world/world-snapshot.hpp"

#include <set>

namespace lc1 {
class AlternateMotion {
  public:
    explicit AlternateMotion(scene::ModelDefinition const &model)
        : clip_(model.find_animation("AlternateMotion"))
    {
    }

    void update(scene::ModelState &pose, CharacterSnapshot const &actor, float delta_seconds,
                bool mounted = false);

  private:
    std::optional<std::size_t> clip_;
    float time_ = 0;
};

class EyeMount {
  public:
    // Capture the model-space reference before placement and animation.
    EyeMount(scene::ModelState const &rest, std::size_t node, glm::mat4 const &offset);
    glm::mat4 animated_transform(scene::ModelState const &model) const;
    glm::mat4 camera_transform(scene::ModelState const &model,
                               CharacterSnapshot const &actor) const;

  private:
    std::size_t node_;
    glm::mat4 offset_;
    glm::mat4 rest_;
};

// Character placements borrow the session scene and shared assets. The main-thread
// snapshot object is stable while its contents are replaced each frame.
class CharacterPresentation {
  public:
    CharacterPresentation(WorldSnapshot const &world, PlayerId observer, ModelResources &resources,
                          ItemPresentation const &items)
        : world_(&world), observer_(observer), resources_(&resources), items_(&items)
    {
    }

    bool sync(scene::Scene &scene);
    void toggle_outfit();
    void prepare_animation(float delta_seconds);
    void finish_animation(float delta_seconds);
    void update_instances(scene::Scene &scene, bool first_person);
    // Adjust a confirmed character hit after the current pose and equipment are committed.
    void attach_arrow(ArrowImpact const &hit, glm::vec3 &point, glm::vec3 &direction);
    void update_lights(ParticleSystem &particles, std::size_t lighting_mode);
    scene::Model const &character_model(std::uint32_t keyid) const;
    scene::Model const *weapon_model(std::uint32_t keyid) const;
    glm::mat4 observer_eye_transform() const;
    CharacterPreview preview(CharacterId id, float yaw, float zoom) const;

  private:
    WorldSnapshot const *world_;
    PlayerId observer_;
    // Non-null session assets outlive all placements and inventory previews.
    ModelResources *resources_;
    ItemPresentation const *items_;
    std::vector<std::size_t> active_;
    // Retain local outfit choices when a placement streams out of the scene.
    std::set<std::uint32_t> alternate_outfits_;
    // Only visible, still-loading actors borrow this scene's temporary placements.
    std::map<std::uint32_t, scene::Model *> placeholders_;

    struct WeaponModel {
        scene::Model *model;
        std::optional<std::size_t> attack_animation;
        WeaponAction action;
        bool operator==(WeaponModel const &) const = default;
    };

    struct ArrowAnchor {
        std::uint64_t serial;
        std::size_t node;
        glm::vec3 point;
        glm::vec3 direction;
    };

    struct CharacterModels {
        std::uint32_t keyid;
        scene::Model *character;
        std::optional<WeaponModel> weapon;
        std::optional<std::size_t> mount;
        std::uint64_t attack_sequence;
        std::uint64_t nod_sequence;
        std::uint64_t hit_sequence = 0;
        bool dead = false;
        std::map<std::uint32_t, WeaponModel> weapons;
        scene::SceneLight *hand_light = nullptr;

        TorchEmitter torch{};
        scene::Model *mallet = nullptr;
        scene::Model *helmet = nullptr;
        scene::Model *shield = nullptr;
        std::optional<std::size_t> head_mount;
        std::optional<EyeMount> eyes_mount;
        std::array<std::optional<std::size_t>, character_animation_count> animations{};
        std::optional<std::size_t> crouch_animation;
        std::optional<std::size_t> prone_animation{};
        AlternateMotion alternate_motion;
        std::vector<std::pair<std::size_t, scene::NodeTransform>> proportion_pose{};
        std::vector<std::pair<std::size_t, scene::NodeTransform>> grip_pose{};
        glm::quat wrist_adjustment{1, 0, 0, 0};
        std::optional<RemielMotion> remiel_motion{};
        bool mounted{};
        std::vector<scene::NodeTransform> previous_gait{};
        std::size_t gait_end{};
        float gait_elapsed{};
        float gait_duration{};
        std::optional<GaitStop> stop{};
        std::optional<glm::vec2> gait_travel{};
        float sprint_weight{};
        glm::vec2 gait_direction{};
        std::vector<ArrowAnchor> arrows{};
        float guard_progress{};
        glm::vec2 guard_axis{};

        std::optional<std::size_t> animation(CharacterAnimation action) const
        {
            return animations[static_cast<std::size_t>(action)];
        }
    };

    std::vector<CharacterModels> character_models_;
    // Placements belong to the scene and are independent of the owner's visibility.
    std::map<HorseId, scene::Model *> horses_;
};
} // namespace lc1
