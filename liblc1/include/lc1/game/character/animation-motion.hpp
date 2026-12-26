#pragma once

#include "lc1/game/character/character-animation.hpp"

#include <array>
#include <filesystem>
#include <glm/vec3.hpp>
#include <map>
#include <optional>
#include <string>

namespace lc1 {
class CharacterMotion;
class WorldCollision;
struct CharacterBody;
struct CharacterIntent;

namespace scene {
struct Transform;
}

enum class ControlStyle { Combat, Gestures };

struct TimedCharacterAnimation {
    CharacterAnimation clip = CharacterAnimation::Idle;
    float seconds = 0;
    float duration = 1;

    float sample_time(float clip_duration) const { return seconds / duration * clip_duration; }
};

struct AnimationMotionClip {
    float duration = 0;
    float speed_from = 0;
    float speed_to = 0;
    CharacterAnimation next = CharacterAnimation::Idle;
    float next_phase = 0;
    float turn = 0;
};

struct AnimationMotion {
    std::string id{};
    std::array<AnimationMotionClip, character_animation_count> clips{};
    float attack_start;
    float attack_end;

    AnimationMotionClip const &operator[](CharacterAnimation action) const
    {
        return clips[static_cast<std::size_t>(action)];
    }
};

// A turn or stop continues even when its initiating input is no longer held.
struct AnimationMotionState {
    CharacterAnimation action = CharacterAnimation::Idle;
    float seconds{};
    glm::vec3 move_direction{};
    float turn_start{};

    struct Limits {
        float run_speed;
        float speed_scale;
        bool can_run;
        bool exhausted;
    };

    struct Step {
        bool moving;
        bool running;
    };

    TimedCharacterAnimation sample(AnimationMotion const &profile) const
    {
        return {action, seconds, profile[action].duration};
    }

    Step advance(float delta_seconds, AnimationMotion const &profile, Limits limits,
                 CharacterIntent const &intent, WorldCollision const &collision,
                 CharacterBody const &body, CharacterMotion &motion, scene::Transform &transform);
};

// Server motion profiles contain gameplay timing, independent of model bindings.
class MotionProfiles {
  public:
    explicit MotionProfiles(std::filesystem::path const &root) : root_(root) {}

    void clear() { profiles_.clear(); }

    auto const &profiles() const { return profiles_; }

    AnimationMotion const &load(std::string const &id);

  private:
    std::filesystem::path root_;
    std::map<std::string, AnimationMotion> profiles_;
};
} // namespace lc1
