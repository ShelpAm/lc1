#pragma once

#include "lc1/game/character/character-model.hpp"
#include "lc1/game/world/item-presentation.hpp"
#include "lc1/game/world/particle-system.hpp"
#include "lc1/game/world/world-snapshot.hpp"

namespace lc1 {
// Character placements borrow the session scene and shared assets. The main-thread
// snapshot object is stable while its contents are replaced each frame.
class CharacterPresentation {
  public:
    CharacterPresentation(WorldSnapshot const &world, PlayerId observer, ModelResources &resources,
                          ItemPresentation const &items)
        : world_(&world), observer_(observer), resources_(&resources), items_(&items)
    {
    }

    void sync(scene::Scene &scene);
    void prepare_animation();
    void finish_animation(float delta_seconds);
    void update_instances(scene::Scene &scene, bool first_person);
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

    struct WeaponModel {
        scene::Model *model;
        std::optional<std::size_t> attack_animation;
        WeaponAction action;
        bool operator==(WeaponModel const &) const = default;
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
        std::optional<std::size_t> eyes_mount;
        glm::mat4 eyes_offset{1};
        std::array<std::optional<std::size_t>, character_animation_count> animations{};
        std::optional<std::size_t> crouch_animation;
        std::optional<std::size_t> prone_animation{};
        std::vector<std::pair<std::size_t, scene::NodeTransform>> proportion_pose{};
        std::optional<RemielMotion> remiel_motion{};
        float sprint_weight{};
        float guard_progress{};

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
