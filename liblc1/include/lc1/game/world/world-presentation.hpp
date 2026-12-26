#pragma once
#include "lc1/game/ui/dialog-presentation.hpp"
#include "lc1/game/ui/translations.hpp"

#include "lc1/game/continent/view.hpp"
#include "lc1/game/world/audio-presentation.hpp"
#include "lc1/game/world/character-presentation.hpp"
#include "lc1/game/world/ore-presentation.hpp"
#include "lc1/game/world/tree-presentation.hpp"
#include "lc1/vk/render/output-settings.hpp"
#include "lc1/vk/render/text-pass.hpp"
#include "lc1/vk/resources/gpu-font.hpp"

#include <map>
#include <set>

namespace lc1 {

class DialogCatalog;

struct WorldPresentationInput {
    bool cycle_lighting = false;
    int exposure_steps = 0;
    bool first_person = false;
    std::optional<glm::vec3> map_focus{};
    std::optional<glm::vec3> camera_position{};
};

struct GameLocation {
    std::string_view region;
    std::string_view place;
};

// Manages GPU resources.
//
// Owns presentation resources. Device, continent and snapshot outlive this presentation;
// submitted GPU work must complete before teardown. Character transforms live only in GameWorld.
class WorldPresentation {
  public:
    WorldPresentation(Device const &device, std::filesystem::path const &asset_root,
                      std::filesystem::path const &presentation_root, Continent const &continent,
                      WorldSnapshot const &world, OutputSettings output, PlayerId observer,
                      DialogCatalog const &dialogs);

    WorldPresentation(WorldPresentation const &) = delete;
    WorldPresentation &operator=(WorldPresentation const &) = delete;
    WorldPresentation(WorldPresentation &&) = delete;
    WorldPresentation &operator=(WorldPresentation &&) = delete;

    ~WorldPresentation() = default;

    scene::Model const &character_model(std::uint32_t keyid) const;
    scene::Model const *weapon_model(std::uint32_t keyid) const;

    // Advance animation before the camera reads its mount.
    // Time is the finite, nonnegative render delta accepted by GameSession.
    // Returns true once terrain streaming at the requested focus is settled.
    bool update(float delta_seconds, WorldPresentationInput const &input);
    // Called after the camera has read the final animated pose.
    void update_listener(scene::FpsCamera const &camera);
    void set_volume(float volume_percent);
    audio::AudioContext const &audio_context() const;
    glm::mat4 observer_eye_transform() const;
    scene::Scene const &scene() const;
    // Shares GPU assets; returned poses include the selected character and current equipment.
    CharacterPreview character_preview(CharacterId id, float yaw, float zoom) const;
    CharacterPreview item_preview(std::uint32_t resource, float yaw, float zoom) const;
    std::vector<WorldTextItem> world_labels(scene::FpsCamera const &camera,
                                            Language language) const;

    DialogPresentation const &dialogs(Language language) const
    {
        return language == Language::SimplifiedChinese && chinese_dialogs_ ? *chinese_dialogs_
                                                                           : english_dialogs_;
    }

    OutputSettings const &output() const;

    GpuFont const &font() const;

    Continent const &continent() const;
    GameLocation location(HudText const &text) const;
    float water_depth(glm::vec3 position) const;

    std::string_view lighting_name(HudText const &text) const
    {
        return text.lighting[lighting_mode_];
    }

    double time_of_day() const;
    float time_rate() const;
    // Finite multiplier in [0.01, 100], validated by the UI.

    int grass_density() const;
    // UI-validated density level in [0, 8], where 4 is the default.
    void set_grass_density(int density);
    FogSettings &fog_settings();

    std::uint32_t object_capacity() const;

  private:
    void update_construction(glm::vec3 position);
    void update_archery(glm::vec3 position);
    bool update_scene(float delta_seconds, WorldPresentationInput const &input);
    // Main-thread snapshot and immutable continent borrows; both outlive this presentation.
    WorldSnapshot const *world_;
    Continent const *continent_;
    PlayerId observer_;

    DialogPresentation english_dialogs_;
    std::optional<DialogPresentation> chinese_dialogs_;
    GpuFont const font_;
    GpuTexture const white_;
    ModelResources resources_;
    TreeModels const tree_models_;
    ContinentView continent_view_;

    Environment environment_;
    ParticleSystem particles_;
    // Scene instances borrow the assets above. The presentation components below borrow scene
    // entries.
    scene::Scene scene_;
    ItemPresentation items_;
    // Placements belong to the scene and are reused by ammo type.
    std::map<std::uint32_t, std::vector<scene::Model *>> arrows_;
    std::vector<scene::Model *> strings_;

    TreePresentation trees_;
    OrePresentation ore_;
    CharacterPresentation characters_;
    // Required scene-owned borrows, valid until scene_ is destroyed.
    std::vector<scene::SceneLight *> lights_;

    struct WallTorch {
        std::uint32_t building;
        scene::Model *model;
        scene::SceneLight *light;
        TorchEmitter emitter{};
    };

    std::vector<WallTorch> wall_torches_;

    struct SiteModels {
        // Scene-owned placements, discarded when the site leaves the visible area.
        std::vector<scene::Model *> markers, parts, supplies;
        scene::SceneLight *light{};
        TorchEmitter emitter{};
        bool active{};
    };

    std::map<unsigned, SiteModels> site_models_;
    OutputSettings output_;
    std::size_t lighting_mode_ = 0;
    int grass_density_ = 4;
    std::vector<scene::Model *> terrain_models_;
    scene::SceneLight *sun_ = nullptr; // Scene-owned, valid until scene_ is destroyed.
    float audio_rate_;
    AudioPresentation audio_;
    std::array<audio::Sound, 4> archery_sounds_;
    std::vector<audio::Source> effects_;
    std::set<std::uint32_t> drawing_;
    std::set<std::pair<CharacterId, std::uint64_t>> airborne_;
    std::uint64_t last_impact_ = 0;
};

} // namespace lc1
