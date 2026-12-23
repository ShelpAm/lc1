#include "frame-scene.hpp"
#include "lc1/vk/render/renderer.hpp"
#include "lc1/vk/resources/command-buffer.hpp"
#include <algorithm>
#include <bit>
#include <cstring>

namespace lc1 {
void Renderer::skin_geometry(CommandBuffer &cmd, FrameResources &resources, FrameScene const &scene,
                             bool ray_queries) const
{
    if (scene.deformations.empty())
        return;

    // Each workgroup owns a contiguous slice of one mesh, including its tail.
    struct Job {
        vk::DeviceAddress input, output, groups, palette;
        std::uint32_t count, padding;
    };

    static_assert(sizeof(Job) == 40 && sizeof(glm::mat4x3) == 48);
    constexpr std::size_t lanes = 128;
    std::size_t groups = 0, palette_bytes = 0;
    for (auto const &pose : scene.deformations) {
        if (ray_queries) {
            auto const count = pose.groups->size() / sizeof(std::uint32_t);
            groups += (count + lanes - 1) / lanes;
        }
        palette_bytes += pose.palette.size_bytes();
    }
    auto const jobs_bytes = groups * sizeof(Job);
    auto const size = jobs_bytes + palette_bytes;
    auto &buffer = resources.skin_parameters;
    auto &staging = resources.skin_staging;
    if (!buffer || buffer->size() < size) {
        auto const capacity = std::bit_ceil(size);
        buffer.emplace(*device_, capacity,
                       vk::BufferUsageFlagBits2::eStorageBuffer |
                           vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                           vk::BufferUsageFlagBits2::eTransferDst,
                       vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                           vma::AllocationCreateFlagBits::eHostAccessAllowTransferInstead |
                           vma::AllocationCreateFlagBits::eMapped);
        staging.reset();
        if (!buffer->is_mapped())
            staging.emplace(*device_, capacity, vk::BufferUsageFlagBits2::eTransferSrc,
                            vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                                vma::AllocationCreateFlagBits::eMapped);
    }

    auto &upload = staging ? *staging : *buffer;
    auto *data = static_cast<std::byte *>(upload.mapped_address());
    auto const base = buffer->device_address();
    std::size_t job_offset = 0, palette_offset = jobs_bytes;
    for (auto const &pose : scene.deformations) {
        if (ray_queries) {
            auto const input = pose.bind_mesh->vertex_address();
            auto const output = pose.mesh->vertex_address();
            auto const count = pose.groups->size() / sizeof(std::uint32_t);
            for (std::size_t i = 0; i < count; i += lanes) {
                Job const job{input + i * sizeof(Vertex),
                              output + i * sizeof(Vertex),
                              pose.groups->device_address() + i * sizeof(std::uint32_t),
                              base + palette_offset,
                              static_cast<std::uint32_t>(std::min(lanes, count - i)),
                              0};
                std::memcpy(data + job_offset, &job, sizeof(job));
                job_offset += sizeof(job);
            }
        }
        std::memcpy(data + palette_offset, pose.palette.data(), pose.palette.size_bytes());
        palette_offset += pose.palette.size_bytes();
    }
    upload.flush(0, size);
    auto const &commands = cmd.raii();
    if (staging) {
        commands.copyBuffer(*staging->raii(), *buffer->raii(), vk::BufferCopy{.size = size});
        vk::MemoryBarrier2 const copied{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                        .dstStageMask =
                                            ray_queries ? vk::PipelineStageFlagBits2::eComputeShader
                                                        : vk::PipelineStageFlagBits2::eVertexShader,
                                        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead};
        commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(copied));
    }
    if (!ray_queries)
        return;
    cmd.bind_descriptor_heap(*resources.descriptor_heap);
    cmd.bind_shaders(std::array{vk::ShaderStageFlagBits::eCompute},
                     std::array{*skin_shader_.raii()});
    // Vulkan guarantees at least 65535 groups on X.
    constexpr std::size_t batch = 65535;
    for (std::size_t first = 0; first < groups; first += batch) {
        auto const address = base + first * sizeof(Job);
        cmd.push_data(std::span{&address, 1});
        commands.dispatch(static_cast<std::uint32_t>(std::min(groups - first, batch)), 1, 1);
    }
    GpuMesh::finish_deformations(*device_, commands, scene.deformations,
                                 resources.ray_scene.scratch());
}
} // namespace lc1
