#include "lc1/game/world/soundscape.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/continent/village.hpp"

#include <glm/glm.hpp>

namespace lc1 {
Soundscape::Soundscape(Continent const &continent)
{
    auto const *tower = continent.location(village::tower);
    if (!continent.location(village::smithy) || !tower)
        return;
    auto const center = (tower->bounds.min + tower->bounds.max) * 0.5F;
    emitters_ = {
        {.clip = "audio/village/wind.wav"},
        {.clip = "audio/village/hammer.wav", .position = village::hearth, .reference_distance = 8},
        {.clip = "audio/village/bell.wav",
         .position = {center.x, 17, center.y},
         .reference_distance = 18}};
}

void Soundscape::update(glm::vec3 listener_position)
{
    if (emitters_.empty())
        return;
    float const presence =
        1 - glm::smoothstep(65.0F, 130.0F,
                            glm::distance(glm::vec2{listener_position.x, listener_position.z},
                                          glm::vec2{0, 130}));
    emitters_[0].position = listener_position;
    emitters_[0].gain = 0.35F * presence;
    emitters_[1].gain = 0.7F * presence;
    emitters_[2].gain = 0.8F * presence;
}

std::span<SoundEmitter const> Soundscape::emitters() const
{
    return emitters_;
}
} // namespace lc1
