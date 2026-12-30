#include "lc1/vk/render/ray-query-scene.hpp"

#include "lc1/vk/render/draw-item.hpp"
#include "lc1/vk/resources/gpu-mesh.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace lc1 {

RayQueryScene::Storage::Storage(Device const &device, std::uint32_t capacity)
    : instance_buffer{device, std::max(capacity, 1U) * sizeof(vk::AccelerationStructureInstanceKHR),
                      vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                          vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR,
                      vma::AllocationCreateFlagBits::eHostAccessSequentialWrite},
      geometry{.geometryType = vk::GeometryTypeKHR::eInstances,
               .geometry =
                   vk::AccelerationStructureGeometryInstancesDataKHR{
                       .data = vk::DeviceOrHostAddressConstKHR{instance_buffer.device_address()}}},
      tlas{device, vk::AccelerationStructureTypeKHR::eTopLevel, geometry, capacity}
{
}

RayQueryScene::RayQueryScene(Device const &device, std::uint32_t capacity)
    : device_{&device}, capacity_{capacity}, scratch_{device}
{
}

void RayQueryScene::begin_frame(bool needed)
{
    scratch_.begin_frame(needed);
    if (!needed) {
        storage_.reset();
        instances_.clear();
    }
}

void RayQueryScene::update(vk::raii::CommandBuffer const &commands, std::span<DrawItem const> draws)
{
    std::vector<vk::AccelerationStructureInstanceKHR> instances;
    instances.reserve(draws.size());
    std::vector<GpuMesh::BlasBuild> pending;
    bool deformed = false;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        auto const &draw = draws[i];
        if (!draw.casts_shadow)
            continue;
        if (!draw.skin_palette)
            draw.mesh->prepare_static_blas(*device_, pending);
        auto &instance = instances.emplace_back();
        // GLM is column-major; Vulkan instance transforms are row-major affine 3x4.
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 4; ++column)
                instance.transform.matrix[row][column] = draw.model_matrix[column][row];
        instance.instanceCustomIndex = static_cast<std::uint32_t>(i);
        instance.mask = 0xff;
        // Mirrored instances and thin walls occlude rays from either side.
        instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        instance.accelerationStructureReference = draw.mesh->acceleration_structure_address();
        deformed |= bool(draw.skin_palette);
    }
    // Reuse scratch between batches instead of reserving it for the whole world.
    for (auto batch : std::views::chunk(pending, 64))
        GpuMesh::build_blas(commands, scratch_, batch);
    // A skinned BLAS can change bounds without changing its address or instance transform.
    if (storage_ && pending.empty() && !deformed && instances == instances_)
        return;
    if (!storage_)
        storage_.emplace(*device_, capacity_);
    if (!instances.empty())
        storage_->instance_buffer.upload(std::as_bytes(std::span{instances}));

    vk::MemoryBarrier2 const before_build{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader |
                        vk::PipelineStageFlagBits2::eFragmentShader |
                        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                         vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                         vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
    };
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(before_build));
    storage_->tlas.build(commands, storage_->geometry, static_cast<std::uint32_t>(instances.size()),
                         scratch_);
    instances_ = std::move(instances);
}

} // namespace lc1
