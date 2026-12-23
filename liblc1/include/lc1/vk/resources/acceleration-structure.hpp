#pragma once

#include "lc1/vk/resources/gpu-buffer.hpp"

#include <optional>
#include <vector>

namespace lc1 {

// One arena per idle frame slot. Consecutive build commands reuse it after a barrier.
// Builds inside one command take disjoint, aligned slices.
class AccelerationScratch {
  public:
    explicit AccelerationScratch(Device const &device);
    void begin_frame(bool needed);
    vk::DeviceSize aligned(vk::DeviceSize size) const;
    vk::DeviceAddress reserve(vk::DeviceSize size);

  private:
    Device const *device_; // Never null. Device outlives the frame slot.
    vk::DeviceSize alignment_;
    std::optional<GpuBuffer> buffer_;
    std::vector<GpuBuffer> retired_;
};

// Owns storage, borrows scratch for the duration of a submission. Device and referenced BLASes must
// outlive it. Build/update only after this frame slot's previous GPU use has completed.
class AccelerationStructure {
  public:
    AccelerationStructure(Device const &device, vk::AccelerationStructureTypeKHR type,
                          vk::AccelerationStructureGeometryKHR const &geometry,
                          std::uint32_t capacity,
                          vk::BuildAccelerationStructureFlagsKHR flags =
                              vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace);
    AccelerationStructure(AccelerationStructure const &) = delete;
    AccelerationStructure &operator=(AccelerationStructure const &) = delete;
    AccelerationStructure(AccelerationStructure &&) = default;
    // Memberwise assignment would free backing storage before the old AS handle.
    AccelerationStructure &operator=(AccelerationStructure &&) = delete;
    ~AccelerationStructure() = default;

    // Borrows geometry through command recording. Update requires an earlier ALLOW_UPDATE build
    // with identical topology. Caller orders batched builds and their consumers.
    vk::AccelerationStructureBuildGeometryInfoKHR
    build_info(vk::AccelerationStructureGeometryKHR const &geometry,
               vk::BuildAccelerationStructureModeKHR mode, vk::DeviceAddress scratch) const;
    vk::DeviceSize scratch_size(vk::BuildAccelerationStructureModeKHR mode) const;
    static void finish_batch(vk::raii::CommandBuffer const &commands);
    void build(vk::raii::CommandBuffer const &commands,
               vk::AccelerationStructureGeometryKHR const &geometry, std::uint32_t primitive_count,
               AccelerationScratch &scratch) const;
    vk::raii::AccelerationStructureKHR const &raii() const;
    vk::DeviceAddress address() const;

  private:
    vk::AccelerationStructureTypeKHR type_;
    vk::BuildAccelerationStructureFlagsKHR flags_;
    std::uint32_t capacity_;
    vk::AccelerationStructureBuildSizesInfoKHR sizes_;
    GpuBuffer storage_;
    // Destroy the AS before its backing storage.
    vk::raii::AccelerationStructureKHR handle_;
    vk::DeviceAddress address_;
};

} // namespace lc1
