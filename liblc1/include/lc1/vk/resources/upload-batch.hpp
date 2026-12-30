#pragma once

#include "lc1/vk/core/device.hpp"
#include "lc1/vk/resources/gpu-buffer.hpp"

#include <vector>

namespace lc1 {
// Borrowed for recording only. The caller retains staging through GPU completion.
struct UploadBatch {
    vk::raii::CommandBuffer const &commands;
    std::vector<GpuBuffer> &staging;
};

// Each streaming job records in its own pool. Only the render thread submits.
struct UploadCommands {
    vk::raii::CommandPool pool;
    vk::raii::CommandBuffers commands;
    vk::raii::Fence fence;
    std::vector<GpuBuffer> staging;

    explicit UploadCommands(Device const &device)
        : pool(device.raii(), {.flags = vk::CommandPoolCreateFlagBits::eTransient,
                               .queueFamilyIndex = device.queue_family()}),
          commands(device.raii(), {.commandPool = *pool,
                                   .level = vk::CommandBufferLevel::ePrimary,
                                   .commandBufferCount = 1}),
          fence(device.raii(), vk::FenceCreateInfo{})
    {
    }

    UploadBatch begin()
    {
        commands.front().begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        return {commands.front(), staging};
    }

    void submit(Device const &device) const
    {
        vk::CommandBufferSubmitInfo command{.commandBuffer = *commands.front()};
        device.raii_queue().submit2(vk::SubmitInfo2{}.setCommandBufferInfos(command), *fence);
    }
};
} // namespace lc1
