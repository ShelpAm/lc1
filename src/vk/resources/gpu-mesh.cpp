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
                vk::BufferUsageFlagBits2::eVertexBuffer | vk::BufferUsageFlagBits2::eTransferDst |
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

void GpuMesh::update_vertices(Device const &device, vk::raii::CommandBuffer const &commands,
                              std::span<MeshDeformation const> updates, bool ray_queries)
{
    if (updates.empty())
        return;
    // One dependency for the whole idle frame slot, before any of its copies or AS updates.
    vk::MemoryBarrier2 const before_update{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eCopy |
                        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite |
                         vk::AccessFlagBits2::eAccelerationStructureReadKHR |
                         vk::AccessFlagBits2::eAccelerationStructureWriteKHR};
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(before_update));

    std::vector<vk::AccelerationStructureGeometryKHR> geometries(updates.size());
    std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> builds;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> ranges(updates.size());
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR const *> range_pointers;
    builds.reserve(updates.size());
    range_pointers.reserve(updates.size());
    for (std::size_t i = 0; i < updates.size(); ++i) {
        auto &mesh = *updates[i].mesh;
        auto const vertices = updates[i].vertices;
        if (vertices.size() != mesh.vertex_count_)
            throw Error("deformation cannot change mesh vertex count");
        mesh.bounds_ = updates[i].bounds;
        if (!mesh.vertex_staging_)
            mesh.vertex_staging_.emplace(device, vertices.size_bytes(),
                                         vk::BufferUsageFlagBits2::eTransferSrc,
                                         vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                                             vma::AllocationCreateFlagBits::eMapped);
        mesh.has_tangents_ = updates[i].has_tangents;
        mesh.vertex_staging_->upload(std::as_bytes(vertices));
        if (!mesh.deformation_initialized_) {
            commands.copyBuffer(*mesh.index_staging_->raii(), *mesh.indices_.raii(),
                                vk::BufferCopy{.size = mesh.index_count_ * sizeof(std::uint32_t)});
        }
        else {
            // The slot fence has completed the first copy; topology never changes.
            mesh.index_staging_.reset();
        }
        commands.copyBuffer(*mesh.vertex_staging_->raii(), *mesh.vertices_.raii(),
                            vk::BufferCopy{.size = vertices.size_bytes()});
        if (ray_queries) {
            geometries[i] = mesh.acceleration_geometry();
            if (!mesh.acceleration_structure_)
                mesh.acceleration_structure_.emplace(
                    device, vk::AccelerationStructureTypeKHR::eBottomLevel, geometries[i],
                    mesh.index_count_ / 3,
                    vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastBuild |
                        vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate);
            builds.push_back(mesh.acceleration_structure_->build_info(
                geometries[i], mesh.acceleration_initialized_
                                   ? vk::BuildAccelerationStructureModeKHR::eUpdate
                                   : vk::BuildAccelerationStructureModeKHR::eBuild));
            ranges[i].primitiveCount = mesh.index_count_ / 3;
            range_pointers.push_back(&ranges[i]);
            mesh.acceleration_initialized_ = true;
        }
    }
    vk::MemoryBarrier2 const copied{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eVertexAttributeInput |
                        vk::PipelineStageFlagBits2::eIndexInput |
                        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eVertexAttributeRead |
                         vk::AccessFlagBits2::eIndexRead | vk::AccessFlagBits2::eShaderRead};
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(copied));
    // Each mesh owns distinct BLAS storage and scratch, so these builds can run independently.
    if (!builds.empty())
        commands.buildAccelerationStructuresKHR(builds, range_pointers);
    vk::MemoryBarrier2 const built{
        .srcStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
        .srcAccessMask = vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
        .dstStageMask = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                        vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eAccelerationStructureReadKHR};
    commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(built));
    for (auto const &update : updates)
        update.mesh->deformation_initialized_ = true;
}

void GpuMesh::ensure_acceleration_structure(Device const &device,
                                            vk::raii::CommandBuffer const &commands) const
{
    if (acceleration_initialized_)
        return;
    auto const geometry = acceleration_geometry();
    acceleration_structure_.emplace(device, vk::AccelerationStructureTypeKHR::eBottomLevel,
                                    geometry, index_count_ / 3);
    acceleration_structure_->build(commands, geometry, index_count_ / 3);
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
