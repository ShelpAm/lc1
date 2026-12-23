#pragma once

#include "lc1/vk/resources/acceleration-structure.hpp"

#include <optional>
#include <ranges>
#include <span>
#include <vector>

namespace lc1 {

struct DrawItem;

// One frame slot's TLAS, shared by all ray-query passes. Its referenced BLASes
// outlive GPU execution. Record after the slot fence and any skinned BLAS updates.
class RayQueryScene {
  public:
    RayQueryScene(Device const &device, std::uint32_t capacity);
    void begin_frame(bool needed);

    AccelerationScratch &scratch() { return scratch_; }

    void update(vk::raii::CommandBuffer const &commands, std::span<DrawItem const> draws);

    // Available after update(), including when the TLAS contains no instances.
    vk::DeviceAddress address() const { return storage_.value().tlas.address(); }

    // Each custom index addresses the original frame draw and its material.
    auto draw_indices() const
    {
        return instances_ | std::views::transform([](auto const &instance) {
                   return static_cast<std::uint32_t>(instance.instanceCustomIndex);
               });
    }

  private:
    struct Storage {
        Storage(Device const &device, std::uint32_t capacity);
        GpuBuffer instance_buffer;
        vk::AccelerationStructureGeometryKHR geometry;
        AccelerationStructure tlas;
    };

    Device const *device_; // Non-owning and non-null. The device outlives the frame slot.
    std::uint32_t capacity_;
    AccelerationScratch scratch_;
    std::optional<Storage> storage_;
    std::vector<vk::AccelerationStructureInstanceKHR> instances_;
};

} // namespace lc1
