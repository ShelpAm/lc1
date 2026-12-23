#include "lc1/vk/resources/gpu-mesh.hpp"
#include <print>

namespace lc1 {

void GpuMesh::update_bounds(std::span<Vertex const> vertices)
{
    bounds_ = {glm::vec3{std::numeric_limits<float>::max()},
               glm::vec3{std::numeric_limits<float>::lowest()}};
    for (auto const &vertex : vertices) {
        bounds_[0] = glm::min(bounds_[0], vertex.position);
        bounds_[1] = glm::max(bounds_[1], vertex.position);
    }
}

GpuMesh::GpuMesh(Device const &device, std::size_t vertex_count,
                 std::span<std::uint32_t const> indices)
    : vertices_{device, vertex_count * sizeof(Vertex),
                vk::BufferUsageFlagBits2::eVertexBuffer | vk::BufferUsageFlagBits2::eStorageBuffer |
                    vk::BufferUsageFlagBits2::eTransferSrc |
                    vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                    vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
      vertex_count_{static_cast<std::uint32_t>(vertex_count)},
      indices_{device, indices.size_bytes(),
               vk::BufferUsageFlagBits2::eIndexBuffer | vk::BufferUsageFlagBits2::eTransferDst |
                   vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                   vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
      index_count_{static_cast<std::uint32_t>(indices.size())}, index_type_{vk::IndexType::eUint32}
{
    index_staging_.emplace(device, indices.size_bytes(), vk::BufferUsageFlagBits2::eTransferSrc,
                           vma::AllocationCreateFlagBits::eHostAccessSequentialWrite);
    index_staging_->upload(std::as_bytes(indices));
}

vk::AccelerationStructureGeometryKHR GpuMesh::acceleration_geometry() const
{
    vk::AccelerationStructureGeometryTrianglesDataKHR const triangles{
        .vertexFormat = vk::Format::eR32G32B32Sfloat,
        .vertexData = vk::DeviceOrHostAddressConstKHR{vertices_.device_address() +
                                                      offsetof(Vertex, position)},
        .vertexStride = sizeof(Vertex),
        .maxVertex = vertex_count_ - 1,
        .indexType = index_type_,
        .indexData = vk::DeviceOrHostAddressConstKHR{indices_.device_address()},
    };
    vk::AccelerationStructureGeometryKHR geometry{
        .geometryType = vk::GeometryTypeKHR::eTriangles,
        .flags = vk::GeometryFlagBitsKHR::eOpaque,
    };
    geometry.geometry.triangles = triangles;
    return geometry;
}

void GpuMesh::finish_deformations(Device const &device, vk::raii::CommandBuffer const &commands,
                                  std::span<MeshDeformation const> updates,
                                  AccelerationScratch &scratch)
{
    if (updates.empty())
        return;
    std::vector<vk::AccelerationStructureGeometryKHR> geometries(updates.size());
    std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> builds;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> ranges(updates.size());
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR const *> range_pointers;
    vk::DeviceSize scratch_bytes = 0;
    builds.reserve(updates.size());
    range_pointers.reserve(updates.size());
    for (std::size_t i = 0; i < updates.size(); ++i) {
        auto &mesh = *updates[i].mesh;
        mesh.bounds_ = updates[i].bounds;
        mesh.has_tangents_ = updates[i].has_tangents;
        if (!mesh.deformation_initialized_) {
            commands.copyBuffer(*mesh.index_staging_->raii(), *mesh.indices_.raii(),
                                vk::BufferCopy{.size = mesh.index_count_ * sizeof(std::uint32_t)});
        }
        else {
            // The slot fence has completed the first copy; topology never changes.
            mesh.index_staging_.reset();
        }
        geometries[i] = mesh.acceleration_geometry();
        if (!mesh.acceleration_structure_)
            mesh.acceleration_structure_.emplace(
                device, vk::AccelerationStructureTypeKHR::eBottomLevel, geometries[i],
                mesh.index_count_ / 3,
                vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastBuild |
                    vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate);
        auto const mode = mesh.acceleration_initialized_
                              ? vk::BuildAccelerationStructureModeKHR::eUpdate
                              : vk::BuildAccelerationStructureModeKHR::eBuild;
        // Resolve aligned offsets once the full batch size is known.
        builds.push_back(
            mesh.acceleration_structure_->build_info(geometries[i], mode, scratch_bytes));
        scratch_bytes += scratch.aligned(mesh.acceleration_structure_->scratch_size(mode));
        ranges[i].primitiveCount = mesh.index_count_ / 3;
        range_pointers.push_back(&ranges[i]);
    }
    vk::MemoryBarrier2 const ready{
        .srcStageMask =
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask =
            vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eVertexAttributeInput |
                        vk::PipelineStageFlagBits2::eIndexInput |
                        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead |
                         vk::AccessFlagBits2::eIndexRead | vk::AccessFlagBits2::eShaderRead |
                         vk::AccessFlagBits2::eAccelerationStructureReadKHR};
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(ready));
    auto const base = scratch.reserve(scratch_bytes);
    for (auto &build : builds)
        build.scratchData.deviceAddress += base;
    commands.buildAccelerationStructuresKHR(builds, range_pointers);
    AccelerationStructure::finish_batch(commands);
    for (auto const &update : updates) {
        update.mesh->deformation_initialized_ = true;
        update.mesh->acceleration_initialized_ = true;
    }
}

void GpuMesh::ensure_acceleration_structure(Device const &device,
                                            vk::raii::CommandBuffer const &commands,
                                            AccelerationScratch &scratch) const
{
    if (acceleration_initialized_)
        return;
    auto const geometry = acceleration_geometry();
    acceleration_structure_.emplace(device, vk::AccelerationStructureTypeKHR::eBottomLevel,
                                    geometry, index_count_ / 3);
    acceleration_structure_->build(commands, geometry, index_count_ / 3, scratch);
    acceleration_initialized_ = true;
}

void GpuMesh::draw(vk::raii::CommandBuffer const &command_buffer,
                   std::optional<std::uint32_t> index_count) const
{
    command_buffer.bindVertexBuffers(0, *vertices_.raii(), vk::DeviceSize{0});
    command_buffer.bindIndexBuffer(*indices_.raii(), vk::DeviceSize{0}, index_type_);
    spdlog::trace("[GpuMesh] drawing {} vertices, {} indices", vertex_count_, index_count_);
    command_buffer.drawIndexed(index_count.value_or(index_count_), 1, 0, 0, 0);
}

} // namespace lc1

namespace lc1 {

vk::DeviceAddress GpuMesh::vertex_address() const
{
    return vertices_.device_address();
}

vk::DeviceAddress GpuMesh::index_address() const
{
    return indices_.device_address();
}

std::uint32_t GpuMesh::index_stride() const
{
    return index_type_ == vk::IndexType::eUint16 ? 2U : 4U;
}

bool GpuMesh::has_tangents() const
{
    return has_tangents_;
}

vk::DeviceAddress GpuMesh::acceleration_structure_address() const
{
    return acceleration_structure_.value().address();
}

} // namespace lc1
