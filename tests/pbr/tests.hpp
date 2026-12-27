#pragma once

#include "lc1/vk/core/common.hpp"

namespace lc1 {
class Device;
class Instance;
class VulkanLoader;
class Window;
struct FrameResources;
} // namespace lc1

namespace tests::pbr {
void ddgi_candidate_tests(lc1::Device const &device, lc1::FrameResources &frame);
void ddgi_tests(lc1::Device const &device);
void material_tests(lc1::Device const &device, vk::SampleCountFlagBits samples);
void mutable_material_tests(lc1::Device const &device);
void normal_map_tests(lc1::Device const &device, vk::SampleCountFlagBits samples);
void model_animation_test(lc1::Device const &device);
void player_models_test(lc1::Device const &device);
void particle_render_test(lc1::Device const &device, vk::SampleCountFlagBits samples);
void inventory_preview_test(lc1::Device const &device, lc1::VulkanLoader const &loader,
                            lc1::Instance const &instance, lc1::Window const &window);
void first_person_test(lc1::Device const &device);
void campfire_test(lc1::Device const &device);
void campfire_benchmark(lc1::Device const &device);
void city_wall_test(lc1::Device const &device);
void construction_test(lc1::Device const &device);
void shovel_test(lc1::Device const &device);
void tree_test(lc1::Device const &device);
void torch_test(lc1::Device const &device);
void fog_test(lc1::Device const &device, vk::SampleCountFlagBits samples);
void cluster_test(lc1::Device const &device);
void village_test(lc1::Device const &device);
void shop_signs_test(lc1::Device const &device);
void world_text_test(lc1::Device const &device);
void horizon_test(lc1::Device const &device);
void showcase_test(lc1::Device const &device);
} // namespace tests::pbr
