#pragma once

#include <glm/vec3.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace lc1 {
struct EnvironmentDefinition;
struct WorldSnapshot;

// Logical looping ambience; no decoded buffers or playback handles.
struct SoundEmitter {
    std::string_view clip; // Asset-root-relative ID borrowed from environment.
    glm::vec3 position{};
    float gain = 0;
    float reference_distance = 1;
};

class Soundscape {
  public:
    explicit Soundscape(EnvironmentDefinition const &environment);
    void update(glm::vec3 listener_position);
    // A single strike per active defense, independent of later breaches and retreats.
    std::optional<glm::vec3> alarm(WorldSnapshot const &world, glm::vec3 observer);
    // Membership and order stay fixed for this soundscape's lifetime.
    std::span<SoundEmitter const> emitters() const;

  private:
    EnvironmentDefinition const *environment_; // Required immutable borrow, outlives Soundscape.
    std::vector<SoundEmitter> emitters_;
    std::vector<std::pair<unsigned, unsigned>> sounded_;
};
} // namespace lc1
