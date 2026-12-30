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

GpuMesh::GpuMesh(Device const &device, std::size_t vertex_count, GpuBuffer const &indices)
    : vertices_{device, vertex_count * sizeof(Vertex),
                vk::BufferUsageFlagBits2::eVertexBuffer | vk::BufferUsageFlagBits2::eStorageBuffer |
                    vk::BufferUsageFlagBits2::eTransferSrc |
                    vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                    vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
      vertex_count_{static_cast<std::uint32_t>(vertex_count)}, skin_indices_{&indices},
      index_count_{static_cast<std::uint32_t>(indices.size() / sizeof(std::uint32_t))},
      index_type_{vk::IndexType::eUint32}
{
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
        .indexData = vk::DeviceOrHostAddressConstKHR{index_buffer().device_address()},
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
    std::vector<BlasBuild> pending;
    pending.reserve(updates.size());
    for (auto const &update : updates) {
        auto &mesh = *update.mesh;
        mesh.bounds_ = update.bounds;
        mesh.has_tangents_ = update.has_tangents;
        auto const &build = pending.emplace_back(&mesh, mesh.acceleration_geometry());
        if (!mesh.acceleration_structure_)
            mesh.acceleration_structure_.emplace(
                device, vk::AccelerationStructureTypeKHR::eBottomLevel, build.geometry,
                mesh.triangle_count(),
                vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastBuild |
                    vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate);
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
    build_blas(commands, scratch, pending);
}

void GpuMesh::prepare_static_blas(Device const &device, std::vector<BlasBuild> &pending) const
{
    if (acceleration_structure_)
        return;
    auto const &build = pending.emplace_back(this, acceleration_geometry());
    acceleration_structure_.emplace(device, vk::AccelerationStructureTypeKHR::eBottomLevel,
                                    build.geometry, triangle_count());
}

void GpuMesh::build_blas(vk::raii::CommandBuffer const &commands, AccelerationScratch &scratch,
                         std::span<BlasBuild const> pending)
{
    std::vector<vk::AccelerationStructureBuildGeometryInfoKHR> builds;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> ranges(pending.size());
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR const *> range_pointers;
    vk::DeviceSize scratch_bytes = 0;
    builds.reserve(pending.size());
    range_pointers.reserve(pending.size());
    for (std::size_t i = 0; i < pending.size(); ++i) {
        auto const &mesh = *pending[i].mesh;
        auto const mode = mesh.acceleration_initialized_
                              ? vk::BuildAccelerationStructureModeKHR::eUpdate
                              : vk::BuildAccelerationStructureModeKHR::eBuild;
        // Resolve aligned offsets once the full batch size is known.
        builds.push_back(
            mesh.acceleration_structure_->build_info(pending[i].geometry, mode, scratch_bytes));
        scratch_bytes += scratch.aligned(mesh.acceleration_structure_->scratch_size(mode));
        ranges[i].primitiveCount = mesh.triangle_count();
        range_pointers.push_back(&ranges[i]);
    }
    auto const base = scratch.reserve(scratch_bytes);
    for (auto &build : builds)
        build.scratchData.deviceAddress += base;
    commands.buildAccelerationStructuresKHR(builds, range_pointers);
    AccelerationStructure::finish_batch(commands);
    for (auto const &build : pending) {
        build.mesh->acceleration_initialized_ = true;
    }
}

void GpuMesh::draw(vk::raii::CommandBuffer const &command_buffer,
                   std::optional<std::uint32_t> index_count) const
{
    command_buffer.bindVertexBuffers(0, *vertices_.raii(), vk::DeviceSize{0});
    command_buffer.bindIndexBuffer(*index_buffer().raii(), vk::DeviceSize{0}, index_type_);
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
    return index_buffer().device_address();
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
