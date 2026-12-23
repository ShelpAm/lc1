#include "lc1/vk/resources/acceleration-structure.hpp"
#include "lc1/vk/core/device.hpp"
#include <algorithm>
#include <utility>

namespace lc1 {
namespace {
vk::AccelerationStructureBuildGeometryInfoKHR
geometry_build_info(vk::AccelerationStructureTypeKHR type,
                    vk::BuildAccelerationStructureFlagsKHR flags,
                    vk::AccelerationStructureGeometryKHR const &geometry)
{
    vk::AccelerationStructureBuildGeometryInfoKHR info{
        .type = type,
        .flags = flags,
        .mode = vk::BuildAccelerationStructureModeKHR::eBuild,
    };
    info.setGeometries(geometry);
    return info;
}

vk::DeviceSize scratch_alignment(Device const &device)
{
    return device.raii_physical()
        .getProperties2<vk::PhysicalDeviceProperties2,
                        vk::PhysicalDeviceAccelerationStructurePropertiesKHR>()
        .get<vk::PhysicalDeviceAccelerationStructurePropertiesKHR>()
        .minAccelerationStructureScratchOffsetAlignment;
}

vk::AccelerationStructureBuildSizesInfoKHR
build_sizes(Device const &device, vk::AccelerationStructureTypeKHR type,
            vk::BuildAccelerationStructureFlagsKHR flags,
            vk::AccelerationStructureGeometryKHR const &geometry, std::uint32_t capacity)
{
    return device.raii().getAccelerationStructureBuildSizesKHR(
        vk::AccelerationStructureBuildTypeKHR::eDevice, geometry_build_info(type, flags, geometry),
        capacity);
}
} // namespace

AccelerationScratch::AccelerationScratch(Device const &device)
    : device_{&device}, alignment_{scratch_alignment(device)}
{
}

void AccelerationScratch::begin_frame(bool needed)
{
    // The slot fence covers all builds recorded with both the current and replaced buffers.
    retired_.clear();
    if (!needed)
        buffer_.reset();
}

vk::DeviceSize AccelerationScratch::aligned(vk::DeviceSize size) const
{
    return (size + alignment_ - 1) & ~(alignment_ - 1);
}

vk::DeviceAddress AccelerationScratch::reserve(vk::DeviceSize size)
{
    auto capacity = size + alignment_;
    if (!buffer_ || buffer_->size() < capacity) {
        if (buffer_) {
            capacity = std::max(capacity, 2 * buffer_->size());
            retired_.push_back(std::move(*buffer_));
        }
        buffer_.emplace(*device_, capacity,
                        vk::BufferUsageFlagBits2::eStorageBuffer |
                            vk::BufferUsageFlagBits2::eShaderDeviceAddress);
    }
    return aligned(buffer_->device_address());
}

AccelerationStructure::AccelerationStructure(Device const &device,
                                             vk::AccelerationStructureTypeKHR type,
                                             vk::AccelerationStructureGeometryKHR const &geometry,
                                             std::uint32_t capacity,
                                             vk::BuildAccelerationStructureFlagsKHR flags)
    : type_{type}, flags_{flags}, capacity_{capacity},
      sizes_{build_sizes(device, type, flags, geometry, capacity)},
      storage_{device, sizes_.accelerationStructureSize,
               vk::BufferUsageFlagBits2::eAccelerationStructureStorageKHR |
                   vk::BufferUsageFlagBits2::eShaderDeviceAddress},
      handle_{device.raii().createAccelerationStructureKHR(
          {.buffer = *storage_.raii(), .size = sizes_.accelerationStructureSize, .type = type})},
      address_{
          device.raii().getAccelerationStructureAddressKHR({.accelerationStructure = *handle_})}
{
}

vk::DeviceSize AccelerationStructure::scratch_size(vk::BuildAccelerationStructureModeKHR mode) const
{
    return mode == vk::BuildAccelerationStructureModeKHR::eUpdate ? sizes_.updateScratchSize
                                                                  : sizes_.buildScratchSize;
}

vk::AccelerationStructureBuildGeometryInfoKHR
AccelerationStructure::build_info(vk::AccelerationStructureGeometryKHR const &geometry,
                                  vk::BuildAccelerationStructureModeKHR mode,
                                  vk::DeviceAddress scratch) const
{
    auto info = geometry_build_info(type_, flags_, geometry);
    info.mode = mode;
    info.srcAccelerationStructure = mode == vk::BuildAccelerationStructureModeKHR::eUpdate
                                        ? *handle_
                                        : vk::AccelerationStructureKHR{};
    info.dstAccelerationStructure = *handle_;
    info.scratchData.deviceAddress = scratch;
    return info;
}

void AccelerationStructure::build(vk::raii::CommandBuffer const &commands,
                                  vk::AccelerationStructureGeometryKHR const &geometry,
                                  std::uint32_t primitive_count, AccelerationScratch &scratch) const
{
    if (primitive_count > capacity_)
        throw Error("acceleration structure build exceeds capacity");
    auto info = build_info(geometry, vk::BuildAccelerationStructureModeKHR::eBuild,
                           scratch.reserve(sizes_.buildScratchSize));
    vk::AccelerationStructureBuildRangeInfoKHR const range{.primitiveCount = primitive_count};
    commands.buildAccelerationStructuresKHR(info, &range);
    finish_batch(commands);
}

void AccelerationStructure::finish_batch(vk::raii::CommandBuffer const &commands)
{
    // Include both scratch reads and writes before a subsequent build reuses the range.
    // Also order BLAS -> TLAS and TLAS -> fragment and compute ray queries across submissions.
    vk::MemoryBarrier2 const barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                         vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eComputeShader |
                        vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                         vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
    };
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
}

} // namespace lc1

namespace lc1 {

vk::raii::AccelerationStructureKHR const &AccelerationStructure::raii() const
{
    return handle_;
}

vk::DeviceAddress AccelerationStructure::address() const
{
    return address_;
}

} // namespace lc1
