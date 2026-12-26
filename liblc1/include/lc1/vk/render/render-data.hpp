#pragma once

#include "lc1/scene/lights/light.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace lc1 {

// Matches PassData in shaders/pass_data.slang. Unused fields stay zero.
struct PassData {
    std::uint32_t lights{};
    std::uint32_t temporal{};
    std::uint32_t current_visibility{};
    std::uint32_t current_surface{};
    std::uint32_t history_visibility{};
    std::uint32_t history_surface{};
    std::uint32_t resolved_visibility{};
    std::uint32_t tone_map{};
    std::uint32_t hdr_image{};
    std::uint32_t bloom_image{};
    std::uint32_t bloom_sampler{};
};

static_assert(sizeof(PassData) == 44);

struct ToneMapData {
    glm::vec4 output; // Exposure, manual sRGB encoding (0/1), Bloom strength, reserved.
    glm::vec4 extent; // Output width/height and HDR width/height.
};

static_assert(sizeof(ToneMapData) == 32);

// Scene uniforms shared by the material, visibility and DDGI shaders; see frame_uniforms.slang.
struct CameraData {
    glm::mat4 view;
    glm::mat4 proj;
    glm::vec4 position;      // World-space camera position; w is unused.
    glm::vec4 fog_radiance;  // Linear HDR color; w enables distance fog.
    glm::vec4 fog_distances; // Start/end in metres; zw reserved.
};

// A layer spans the grid plus a one-cell border. Each sample stores the previous
// and current surface level, current depth and either the fine floor in grid
// coordinates or the regional velocity packed as two biased 12-bit values.
struct WaterGrid {
    static constexpr int side = 32;
    static constexpr int pitch = side + 2;
    static constexpr int stride = pitch * pitch;
    std::vector<glm::vec4> samples;
    bool regional = false;
};

// Open-addressed table keyed by quarter-metre XZ. One pair of vectors per layer.
struct WaterField {
    struct Sample {
        glm::vec4 position{}; // grid x,z, surface elevation, wetness (zero means unused)
        glm::vec4 motion{};   // velocity x,z, depth (zero for drying banks), floor elevation
    };

    std::vector<Sample> cells;
};

struct WaterPlacement {
    std::shared_ptr<WaterGrid const> grid{};
    std::uint32_t layer{};
    float blend{};
    float time{};
};

struct ObjectData {
    glm::mat4 model;
    glm::mat4 normal_transform; // Inverse transpose; padded to match shader matrices.
    std::uint64_t water_address{};
    std::uint32_t water_pitch{};
    std::uint32_t water_layer{};
    float water_blend{};
    float water_time{};
    std::uint32_t water_layers{};
    std::uint32_t regional_water{};
};

static_assert(sizeof(CameraData) == 176 && offsetof(CameraData, position) == 128 &&
              offsetof(CameraData, fog_radiance) == 144 &&
              offsetof(CameraData, fog_distances) == 160);
static_assert(sizeof(ObjectData) == 160 && offsetof(ObjectData, water_address) == 128 &&
              offsetof(ObjectData, normal_transform) == 64);

constexpr auto max_num_lights = 256U;
constexpr auto max_shadow_lights = 10U; // Packed visibility channels.
constexpr auto cluster_threshold = 10U;
constexpr auto cluster_columns = 16U, cluster_rows = 9U, cluster_slices = 24U;

struct LightsData {
    std::uint32_t count{};
    std::uint32_t shadow_count{};
    std::uint64_t clusters{};
    std::array<scene::Light, max_num_lights> lights;
};

static_assert(offsetof(LightsData, lights) == 16);
} // namespace lc1
