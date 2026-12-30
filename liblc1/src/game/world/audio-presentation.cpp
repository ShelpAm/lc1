#include "lc1/game/world/audio-presentation.hpp"
#include "lc1/game/world/environment.hpp"

#include <algorithm>

namespace lc1 {
AudioPresentation::AudioPresentation(EnvironmentDefinition const &environment,
                                     std::filesystem::path const &asset_root, float rate)
    : soundscape_(environment)
{
    for (auto const &emitter : soundscape_.emitters()) {
        auto &source = sources_.emplace_back(context_);
        source.set_looping(true);
        source.set_gain(emitter.gain);
        source.set_pitch(rate);
        source.set_reference_distance(emitter.reference_distance);
        source.set_position(emitter.position.x, emitter.position.y, emitter.position.z);
        source.play(audio::Sound::load_from_file(context_, asset_root / emitter.clip));
    }
    if (auto const &alarm = environment.alarm) {
        alarm_ = audio::Sound::load_from_file(context_, asset_root / alarm->clip);
        bell_.set_pitch(rate);
        bell_.set_gain(alarm->gain);
        bell_.set_reference_distance(alarm->reference_distance);
    }
    set_volume(50.0F);
}

void AudioPresentation::update(glm::vec3 position, glm::vec3 forward, glm::vec3 up)
{
    listener_.set_position(position.x, position.y, position.z);
    listener_.set_orientation(forward.x, forward.y, forward.z, up.x, up.y, up.z);
    soundscape_.update(position);
    auto const emitters = soundscape_.emitters();
    for (std::size_t i = 0; i < emitters.size(); ++i) {
        auto const &emitter = emitters[i];
        sources_[i].set_position(emitter.position.x, emitter.position.y, emitter.position.z);
        sources_[i].set_gain(emitter.gain);
    }
}

void AudioPresentation::update_alarm(WorldSnapshot const &world, glm::vec3 observer)
{
    if (!alarm_)
        return;
    if (auto position = soundscape_.alarm(world, observer)) {
        bell_.set_position(position->x, position->y, position->z);
        bell_.play(alarm_);
    }
}

void AudioPresentation::set_time_rate(float rate)
{
    bell_.set_pitch(rate);
    for (auto &source : sources_)
        source.set_pitch(rate);
}

void AudioPresentation::set_volume(float volume_percent)
{
    // Squaring the slider position gives finer control at low volume.
    float const normalized = std::clamp(volume_percent / 100.0F, 0.0F, 1.0F);
    listener_.set_gain(normalized * normalized);
}

audio::AudioContext const &AudioPresentation::context() const
{
    return context_;
}
} // namespace lc1
