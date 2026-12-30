#include "lc1/game/world/soundscape.hpp"
#include "lc1/game/world/environment.hpp"
#include "lc1/game/world/world-snapshot.hpp"
#include <algorithm>

namespace lc1 {
Soundscape::Soundscape(EnvironmentDefinition const &environment) : environment_(&environment)
{
    for (auto const &sound : environment.sounds)
        emitters_.push_back({.clip = sound.clip,
                             .position = sound.position,
                             .reference_distance = sound.reference_distance});
}

void Soundscape::update(glm::vec3 listener_position)
{
    for (std::size_t i = 0; i < emitters_.size(); ++i) {
        auto const &sound = environment_->sounds[i];
        auto &emitter = emitters_[i];
        if (sound.follow_listener)
            emitter.position = listener_position + sound.position;
        emitter.gain = sound.gain * environment_->zones[sound.zone].weight(listener_position);
    }
}

std::optional<glm::vec3> Soundscape::alarm(WorldSnapshot const &world, glm::vec3 observer)
{
    // Keep the same alert silent when leaving and returning to its hearing range.
    std::erase_if(sounded_, [&](auto owner) {
        return std::ranges::none_of(world.defenses, [&](auto const &state) {
            return state.phase >= DefensePhase::Alarm &&
                   owner == std::pair{state.town, state.party};
        });
    });
    auto const *alert = world.nearest_defense(observer);
    if (!alert || alert->phase < DefensePhase::Alarm)
        return {};
    auto const owner = std::pair{alert->town, alert->party};
    if (std::ranges::contains(sounded_, owner))
        return {};
    auto const bell = std::ranges::find_if(world.sites, [&](BuildSite const &site) {
        return site.kind == BuildKind::Bell && site.complete() && site.lit.value() &&
               site.town.value() == alert->town && site.party == alert->party;
    });
    if (bell == world.sites.end())
        return {};
    sounded_.push_back(owner);
    return bell->position();
}

std::span<SoundEmitter const> Soundscape::emitters() const
{
    return emitters_;
}
} // namespace lc1
