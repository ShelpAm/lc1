#include "lc1/game/continent/continent.hpp"
#include "lc1/game/world/environment.hpp"
#include "lc1/scene/lights/sphere-light.hpp"
#include "presentation-yaml.hpp"
#include <algorithm>
#include <cmath>

namespace lc1 {
namespace {

struct Sound {
    std::string clip;
    std::string anchor;
    glm::vec3 offset;
    float gain;
    float reference_distance;
};

struct Zone {
    std::array<float, 2> center;
    float inner_radius;
    float outer_radius;
    std::vector<Sound> sounds;
};

struct Sphere {
    std::string anchor;
    glm::vec3 offset;
    glm::vec3 color;
    float intensity;
    float radius;
    float range;
    std::uint32_t shadow_samples;
};

struct Effect {
    StationaryEffect effect;
    std::string anchor;
    glm::vec3 offset;
};

struct Map {
    std::vector<std::string> continents;

    struct Defaults {
        Daylight daylight;
        Daylight moonlight;
        EnvironmentDefinition::Sky sky;
        FogSettings fog;
    } environment;

    rfl::DefaultVal<std::map<std::string, glm::vec3>> anchors;
    std::vector<Zone> zones;
    rfl::DefaultVal<std::vector<std::string>> wall_torches;
    rfl::DefaultVal<std::optional<AlarmSound>> alarm;
    std::vector<Sphere> sphere_lights;
    std::vector<Effect> effects;
};
} // namespace

EnvironmentDefinition EnvironmentDefinition::load(std::filesystem::path const &path,
                                                  Continent const &continent)
{
    auto const maps = read_presentation_yaml<std::vector<Map>>(path);
    auto const &id = continent.identity().id;
    Map const *found = nullptr;
    for (auto const &map : maps) {
        if (!std::ranges::contains(map.continents, id))
            continue;
        if (found)
            throw Error("{}: multiple environments for continent {}", path.string(), id);
        found = &map;
    }
    if (!found)
        throw Error("{}: no environment for continent {}", path.string(), id);
    auto const &base = found->environment;
    if (!(base.fog.start >= 0 && base.fog.end > base.fog.start && std::isfinite(base.fog.end)))
        throw Error("{}: invalid fog range for {}", path.string(), id);
    EnvironmentDefinition result{base.daylight,
                                 base.sky,
                                 base.fog,
                                 {},
                                 {},
                                 {},
                                 {},
                                 base.moonlight,
                                 found->wall_torches.value(),
                                 found->alarm.value()};
    auto const check_sound = [&](auto const &sound) {
        if (sound.clip.empty() ||
            !(sound.reference_distance > 0 && sound.gain >= 0 &&
              std::isfinite(sound.reference_distance) && std::isfinite(sound.gain)))
            throw Error("{}: invalid sound emitter {}", path.string(), sound.clip);
    };
    if (result.alarm)
        check_sound(*result.alarm);
    auto anchors = continent.anchors();
    anchors.emplace("World", glm::vec3{0});
    anchors.emplace("Spawn", continent.spawn());
    for (auto const &[name, point] : found->anchors.value())
        if (name.empty() || name == "Listener" || !anchors.emplace(name, point).second)
            throw Error("{}: invalid or duplicate map anchor '{}' for {}", path.string(), name, id);
    auto const origin = [&](std::string const &name) {
        auto const it = anchors.find(name);
        if (it == anchors.end())
            throw Error("{}: unknown anchor '{}' for {}", path.string(), name, id);
        return it->second;
    };
    for (auto const &zone : found->zones) {
        if (!(zone.inner_radius >= 0 && zone.outer_radius > zone.inner_radius &&
              std::isfinite(zone.outer_radius)))
            throw Error("{}: invalid zone radii for {}", path.string(), id);
        auto const index = result.zones.size();
        result.zones.push_back(
            {{zone.center[0], zone.center[1]}, zone.inner_radius, zone.outer_radius});
        for (auto const &sound : zone.sounds) {
            check_sound(sound);
            bool const follow = sound.anchor == "Listener";
            result.sounds.push_back({sound.clip,
                                     follow ? sound.offset : origin(sound.anchor) + sound.offset,
                                     follow, sound.gain, sound.reference_distance, index});
        }
    }
    for (auto const &light : found->sphere_lights) {
        if (!std::isfinite(light.range) || light.range <= 0)
            throw Error("invalid local light range at {}", light.anchor);
        result.lights.push_back(to_light(
            scene::SphereLight{.base = {.color = light.color, .intensity = light.intensity},
                               .position = origin(light.anchor) + light.offset,
                               .radius = light.radius,
                               .shadow_sample_count = light.shadow_samples,
                               .range = light.range}));
    }
    for (auto const &effect : found->effects)
        result.effects.push_back({effect.effect, origin(effect.anchor) + effect.offset});
    return result;
}
} // namespace lc1
