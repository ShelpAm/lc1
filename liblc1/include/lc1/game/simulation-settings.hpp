#pragma once
#include "lc1/game/world/construction.hpp"
#include <cstdint>
#include <filesystem>

namespace lc1 {
struct WorldSettings {
    std::uint32_t tick_rate = 60;
    float time_scale = 1.0F;
    double initial_hour = 9;
    double seconds_per_hour = 60.0;
};

struct PhysicsSettings {
    float gravity = 9.8F;
    double max_step_seconds = 1.0 / 60.0;
};

struct CharacterSettings {
    float turn_degrees_per_second = 540.0F;
    float ai_acceleration = 8.F;
    float ai_braking = 12.F;
    float sprint_seconds = 4.F;
    float sprint_resume_fraction = .5F;
    float stamina_recovery_per_second = .19F;
    float crouch_seconds = 0.4F;
    float prone_seconds = 0.7F;
    float crouch_speed_scale = 0.5F;
    float prone_speed_scale = 0.15F;
    float companion_stop_distance = 2.0F;
    float attack_cooldown_seconds = 2.0F;
    float preparation_move_scale = 0.2F;
    float unarmed_damage = 3.0F;
    float unarmed_reach = 0.8F;
};

struct InteractionSettings {
    float pickup_distance = 2.0F;
    float min_alignment = 0.70710678F;
};

struct VillagerSettings {
    float near_distance = 320.0F;
    float far_update_seconds = 0.1F;
    float arrival_radius = 0.42F;
    double meal_start = 5.0;
    double meal_end = 6.5;
    double market_start = 10.5;
    double return_home = 13.0;
    float patrol_seconds = 2.0F;
    float delivery_seconds = 4.0F;
    float trade_seconds = 7.0F;
    float work_seconds = 10.0F;
    float action_cycle_seconds = 3.0F;
    float crouch_seconds = 1.9F;
    float point_start_seconds = 1.8F;
};

struct WeatherSettings {
    std::uint32_t cycle_seconds = 120;
    std::uint32_t rain_start = 20;
    std::uint32_t rain_duration = 20;
    double initial_vapor_depth = 0.002;
    double rain_per_second = 0.00000035;
    double ocean_evaporation = 0.00000005;
    double land_evaporation = 0.00000002;
    double surface_evaporation = 0.00000005;
    double rain_evaporation_scale = 0.5;
    double temperature = 5;
    double daily_amplitude = 4;
    double lapse_rate = 0.0065;
    double relative_humidity = 0.55;
    double wind_speed = 2;
    double initial_snow_depth = 0.12;
    double melt_mm_per_degree_day = 4;
    double infiltration = 0.00001;
    double specific_yield = 0.15;
    double initial_saturated_thickness = 8;
};

struct HydrologySettings {
    double time_scale = 1.0;
    std::uint32_t tick_rate = 4;
    double bank_drying_seconds = 24.0;
    double runoff_fraction = 0.5;
    double flow_rate = 0.8;
    double inertia_decay_seconds = 0.5;
    double max_transfer_fraction = 0.45;
    bool mixed_swe = false;
    float gravity = PhysicsSettings{}.gravity;
};

struct SimulationSettings {
    WorldSettings world;
    PhysicsSettings physics;
    CharacterSettings character;
    InteractionSettings interaction;
    VillagerSettings villager;
    WeatherSettings weather;
    HydrologySettings hydrology;
    ConstructionSettings construction{};
    static SimulationSettings load(std::filesystem::path const &server_root);
};
} // namespace lc1
