#include "lc1/vk/resources/gpu-buffer.hpp"

#include "lc1/vk/core/device.hpp"
#include <cstring>

namespace lc1 {

GpuBuffer::GpuBuffer(Device const &device, vk::DeviceSize size, vk::BufferUsageFlags2 usage,
                     vma::AllocationCreateFlags allocation_flags, vk::DeviceSize min_alignment)
    : buffer_{[&] {
          vk::BufferUsageFlags2CreateInfo const usage_info{.usage = usage};
          // Keep the pNext data alive until buffer creation has completed.
          return device.allocator().createBufferWithAlignment(
              {
                  .pNext = &usage_info,
                  .size = size,
                  .sharingMode = vk::SharingMode::eExclusive,
              },
              {
                  .flags = allocation_flags,
                  .usage = vma::MemoryUsage::eAuto,
              },
              min_alignment);
      }()},
      size_{size}
{
}

void GpuBuffer::upload(std::span<std::byte const> data)
{
    if (data.size() > size_)
        throw Error("GpuBuffer::upload: data is larger than the buffer");

    // Frame uniforms stay mapped for the lifetime of their frame slot.
    if (auto *mapped = buffer_.getAllocation().getInfo().pMappedData) {
        std::memcpy(mapped, data.data(), data.size());
        buffer_.getAllocation().flush(0, data.size());
        return;
    }
    // Temporary staging allocations still need a map/unmap pair.
    buffer_.getAllocation().copyFromMemory(data.data(), 0, data.size());
}

bool GpuBuffer::is_mapped() const
{
    return buffer_.getAllocation().getInfo().pMappedData != nullptr;
}

void *GpuBuffer::mapped_address() const
{
    auto *address = buffer_.getAllocation().getInfo().pMappedData;
    if (!address)
        throw Error("GpuBuffer has no persistent mapping");
    return address;
}

void GpuBuffer::flush(vk::DeviceSize offset, vk::DeviceSize size) const
{
    if (offset > size_ || size > size_ - offset)
        throw Error("GpuBuffer::flush: range exceeds the buffer");
    buffer_.getAllocation().flush(offset, size);
}

} // namespace lc1

namespace lc1 {

vk::DeviceAddress GpuBuffer::device_address() const
{
    // getDevice() returns a non-owning vk::Device; reuse the buffer's RAII dispatcher.
    return buffer_.getDevice().getBufferAddress(vk::BufferDeviceAddressInfo{.buffer = *buffer_},
                                                *buffer_.getDispatcher());
}

vk::raii::Buffer const &GpuBuffer::raii() const
{
    return buffer_;
}

vk::DeviceSize GpuBuffer::size() const
{
    return size_;
}

} // namespace lc1
