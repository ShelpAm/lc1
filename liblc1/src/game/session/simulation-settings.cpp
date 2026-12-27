#include "lc1/game/simulation-settings.hpp"
#include "lc1/error.hpp"
#include <cmath>
#include <fstream>
#include <rfl/enums.hpp>
#include <rfl/yaml.hpp>

namespace lc1 {
namespace {
struct SimulationFile {
    struct {
        std::uint32_t tick_rate;
        float time_scale;
    } world;

    struct {
        double max_step_seconds;
    } physics;

    struct {
        float near_distance;
        float far_update_seconds;
    } villager;

    struct {
        double time_scale;
        std::uint32_t tick_rate;
    } hydrology;
};

struct GameplayFile {
    struct {
        double initial_hour;
        double seconds_per_hour;
    } world;

    struct {
        float gravity;
    } physics;

    CharacterSettings character;
    InteractionSettings interaction;

    struct {
        float arrival_radius;
        double meal_start;
        double meal_end;
        double market_start;
        double return_home;
        float patrol_seconds;
        float delivery_seconds;
        float trade_seconds;
        float work_seconds;
        float action_cycle_seconds;
        float crouch_seconds;
        float point_start_seconds;
    } villager;

    WeatherSettings weather;
    ConstructionSettings construction;

    struct {
        double bank_drying_seconds;
        double runoff_fraction;
        double flow_rate;
        double inertia_decay_seconds;
        double max_transfer_fraction;
        bool mixed_swe = false;
    } hydrology;
};

template <typename T> T read_settings(std::filesystem::path const &path)
{
    std::ifstream stream{path};
    if (!stream)
        throw Error("cannot open {}", path.string());
    auto parsed = rfl::yaml::read<T, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!parsed)
        throw Error("cannot read {}: {}", path.string(), parsed.error().what());
    return std::move(*parsed);
}
} // namespace

SimulationSettings SimulationSettings::load(std::filesystem::path const &server_root)
{
    auto const path = server_root / "gameplay.yaml";
    auto const simulation_path = server_root / "simulation.yaml";
    auto const sim = read_settings<SimulationFile>(simulation_path);
    auto const rules = read_settings<GameplayFile>(path);
    auto const &v = rules.villager;
    auto const &h = rules.hydrology;
    SimulationSettings settings{
        .world = {sim.world.tick_rate, sim.world.time_scale, rules.world.initial_hour,
                  rules.world.seconds_per_hour},
        .physics = {rules.physics.gravity, sim.physics.max_step_seconds},
        .character = rules.character,
        .interaction = rules.interaction,
        .villager = {sim.villager.near_distance, sim.villager.far_update_seconds, v.arrival_radius,
                     v.meal_start, v.meal_end, v.market_start, v.return_home, v.patrol_seconds,
                     v.delivery_seconds, v.trade_seconds, v.work_seconds, v.action_cycle_seconds,
                     v.crouch_seconds, v.point_start_seconds},
        .weather = rules.weather,
        .hydrology = {sim.hydrology.time_scale, sim.hydrology.tick_rate, h.bank_drying_seconds,
                      h.runoff_fraction, h.flow_rate, h.inertia_decay_seconds,
                      h.max_transfer_fraction, h.mixed_swe, rules.physics.gravity},
        .construction = rules.construction};
    auto const &[world, physics, character, interaction, villager, weather, hydrology,
                 construction] = settings;
    auto positive = [](double x) { return std::isfinite(x) && x > 0; };
    auto nonnegative = [](double x) { return std::isfinite(x) && x >= 0; };
    auto fraction = [](double x) { return x >= 0 && x <= 1; };
    for (auto kind : build_kinds) {
        auto cost = construction.cost(kind);
        if (!cost.valid(kind))
            throw Error("{}: invalid construction material or duration for {}", path.string(),
                        rfl::enum_to_string(kind));
    }
    if (!(world.initial_hour >= 0 && world.initial_hour < 24))
        throw Error("{}: world.initial_hour must be in [0,24)", path.string());
    if (!positive(world.seconds_per_hour) || !positive(physics.gravity))
        throw Error("{}: world.seconds_per_hour and physics.gravity must be positive",
                    path.string());
    if (!world.tick_rate || !(world.time_scale >= .01F && world.time_scale <= 100))
        throw Error("{}: world requires positive tick_rate and time_scale in [0.01,100]",
                    simulation_path.string());
    if (!positive(float(physics.max_step_seconds)))
        throw Error("{}: physics requires positive max_step_seconds", simulation_path.string());
    if (!positive(character.turn_degrees_per_second) || !positive(character.ai_acceleration) ||
        !positive(character.ai_braking) || !positive(character.sprint_seconds) ||
        !positive(character.sprint_resume_fraction) || character.sprint_resume_fraction > 1 ||
        !positive(character.stamina_recovery_per_second) || !positive(character.crouch_seconds) ||
        !positive(character.prone_seconds) || !fraction(character.crouch_speed_scale) ||
        !fraction(character.prone_speed_scale) || !nonnegative(character.companion_stop_distance) ||
        !nonnegative(character.attack_cooldown_seconds) ||
        !fraction(character.preparation_move_scale) || !nonnegative(character.unarmed_damage) ||
        !positive(character.unarmed_reach))
        throw Error("{}: invalid character timing, distance, damage or speed scale", path.string());
    if (!positive(interaction.pickup_distance) ||
        !(interaction.min_alignment >= -1 && interaction.min_alignment <= 1))
        throw Error("{}: invalid interaction distance or alignment", path.string());
    if (!nonnegative(villager.near_distance) || !nonnegative(villager.far_update_seconds))
        throw Error("{}: invalid villager update distance or interval", simulation_path.string());
    if (!positive(villager.arrival_radius) ||
        !(0 <= villager.meal_start && villager.meal_start <= villager.meal_end &&
          villager.meal_end <= villager.market_start &&
          villager.market_start <= villager.return_home && villager.return_home <= 24) ||
        !positive(villager.patrol_seconds) || !positive(villager.delivery_seconds) ||
        !positive(villager.trade_seconds) || !positive(villager.work_seconds) ||
        !positive(villager.action_cycle_seconds) || !nonnegative(villager.crouch_seconds) ||
        !nonnegative(villager.point_start_seconds))
        throw Error("{}: invalid villager schedule, distance or action timing", path.string());
    if (weather.rain_start >= weather.cycle_seconds ||
        weather.rain_duration > weather.cycle_seconds - weather.rain_start ||
        !nonnegative(weather.initial_vapor_depth) || !nonnegative(weather.rain_per_second) ||
        !nonnegative(weather.ocean_evaporation) || !nonnegative(weather.land_evaporation) ||
        !nonnegative(weather.surface_evaporation) || !fraction(weather.rain_evaporation_scale) ||
        !std::isfinite(weather.temperature) || !nonnegative(weather.daily_amplitude) ||
        !nonnegative(weather.lapse_rate) || !fraction(weather.relative_humidity) ||
        !nonnegative(weather.wind_speed) || !nonnegative(weather.initial_snow_depth) ||
        !nonnegative(weather.melt_mm_per_degree_day) || !nonnegative(weather.infiltration) ||
        !positive(weather.specific_yield) || weather.specific_yield > 1 ||
        !nonnegative(weather.initial_saturated_thickness))
        throw Error("{}: invalid weather cycle, rainfall or evaporation", path.string());
    if (!hydrology.tick_rate || hydrology.tick_rate > 1'000'000'000)
        throw Error("{}: hydrology.tick_rate must be between 1 and 1000000000 Hz",
                    simulation_path.string());
    if (!nonnegative(hydrology.time_scale))
        throw Error("{}: invalid hydrology.time_scale", simulation_path.string());
    if (!positive(hydrology.bank_drying_seconds) || !fraction(hydrology.runoff_fraction) ||
        !nonnegative(hydrology.flow_rate) || !positive(hydrology.inertia_decay_seconds) ||
        !fraction(hydrology.max_transfer_fraction))
        throw Error("{}: invalid hydrology timing or flow parameters", path.string());
    return settings;
}
} // namespace lc1
