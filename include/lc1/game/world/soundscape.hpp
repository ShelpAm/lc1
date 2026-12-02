#pragma once

#include <glm/vec3.hpp>
#include <span>
#include <string_view>
#include <vector>

namespace lc1 {
class Continent;

// Logical looping ambience; no decoded buffers or playback handles.
struct SoundEmitter {
    std::string_view clip; // Asset-root-relative ID with static storage.
    glm::vec3 position{};
    float gain = 0;
    float reference_distance = 1;
};

class Soundscape {
  public:
    explicit Soundscape(Continent const &continent);
    void update(glm::vec3 listener_position);
    // Membership and order stay fixed for this soundscape's lifetime.
    std::span<SoundEmitter const> emitters() const;

  private:
    std::vector<SoundEmitter> emitters_;
};
} // namespace lc1
