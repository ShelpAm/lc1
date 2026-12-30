#pragma once

#include "lc1/audio/audio.hpp"
#include "lc1/game/world/soundscape.hpp"

namespace lc1 {
// Main-thread playback owner, independent of graphics and simulation resources.
class AudioPresentation {
  public:
    // The immutable environment and its clip names outlive this presentation.
    AudioPresentation(EnvironmentDefinition const &environment,
                      std::filesystem::path const &asset_root, float rate);
    AudioPresentation(AudioPresentation const &) = delete;
    AudioPresentation &operator=(AudioPresentation const &) = delete;
    AudioPresentation(AudioPresentation &&) = delete;
    AudioPresentation &operator=(AudioPresentation &&) = delete;

    void update(glm::vec3 position, glm::vec3 forward, glm::vec3 up);
    void update_alarm(WorldSnapshot const &world, glm::vec3 observer);
    void set_volume(float volume_percent);
    void set_time_rate(float rate);
    // Borrowers, including MusicBrowser, must be destroyed before this owner.
    audio::AudioContext const &context() const;

  private:
    Soundscape soundscape_;
    audio::AudioContext context_;
    audio::Listener listener_{context_};
    // One source per fixed emitter; sources retain buffers and die before context_.
    std::vector<audio::Source> sources_;
    audio::Sound alarm_;
    audio::Source bell_{context_};
};
} // namespace lc1
