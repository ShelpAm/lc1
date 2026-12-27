#pragma once

#include "lc1/tangent-space.hpp"
#include "lc1/vertex.hpp"
#include "lc1/vk/core/common.hpp"
#include "lc1/vk/resources/acceleration-structure.hpp"
#include "lc1/vk/resources/gpu-buffer.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include "lc1/vk/resources/upload-batch.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <optional>

#include <spdlog/spdlog.h>

#include <cstdint>
#include <span>
#include <vector>

namespace lc1 {

class Device;
class GpuMesh;

struct MeshDeformation {
    // Borrowed from the idle frame slot, asset and draw snapshot respectively.
    GpuMesh *mesh; // No output buffer on the vertex shader path.
    GpuMesh const *bind_mesh;
    GpuBuffer const *influences;
    std::span<glm::mat4x3 const> palette;
    // Conservative pose metadata remains available without GPU readback.
    std::array<glm::vec3, 2> bounds;
    bool has_tangents;
};

// Something drawable: vertex data on the GPU plus how many vertices to draw.
// A resource, loaded once and shared -- a hundred soldiers are a hundred
// DrawItems pointing at one GpuMesh.
class GpuMesh {
  public:
    // Vertex data lives in DEVICE_LOCAL memory, which the CPU usually cannot map.
    // So it goes through a staging buffer: the CPU writes a host-visible copy, and
    // the GPU copies that into the device-local one.
    template <std::unsigned_integral T>
    GpuMesh(Device const &device, std::span<Vertex const> vertices, std::span<T const> indices,
            UploadBatch *batch = nullptr);

    template <std::ranges::contiguous_range Container>
        requires std::unsigned_integral<std::ranges::range_value_t<Container>>
    GpuMesh(Device const &device, std::span<Vertex const> vertices, Container const &indices)
        : GpuMesh(device, vertices, std::span(indices))
    {
    }

    // Per-slot vertices borrow immutable uint32 indices from the skin binding through GPU use.
    GpuMesh(Device const &device, std::size_t vertex_count, GpuBuffer const &indices);

    // Binds the vertex buffer and draws. The pipeline must already be bound.
    void draw(vk::raii::CommandBuffer const &command_buffer,
              std::optional<std::uint32_t> index_count = {}) const;

    // Each mesh must come from the deformable constructor and occur once in this batch.
    // Current frame slot must be idle. Staging and geometry survive GPU execution.
    static void finish_deformations(Device const &device, vk::raii::CommandBuffer const &commands,
                                    std::span<MeshDeformation const> updates,
                                    AccelerationScratch &scratch);

    struct BlasBuild {
        GpuMesh const *mesh; // Borrowed until the frame completes.
        vk::AccelerationStructureGeometryKHR geometry;
    };

    // Allocate once per shared mesh. Record each nonempty batch before TLAS use.
    void prepare_static_blas(Device const &device, std::vector<BlasBuild> &pending) const;
    static void build_blas(vk::raii::CommandBuffer const &commands, AccelerationScratch &scratch,
                           std::span<BlasBuild const> pending);
    bool has_tangents() const;

    // Local-space bounds of the uploaded vertices, retained without CPU geometry.
    std::array<glm::vec3, 2> const &bounds() const { return bounds_; }

    std::uint32_t vertex_count() const { return vertex_count_; }

    std::uint32_t triangle_count() const { return index_count_ / 3; }

    vk::DeviceAddress acceleration_structure_address() const;
    vk::DeviceAddress vertex_address() const;

    vk::raii::Buffer const &vertex_buffer() const { return vertices_.raii(); }

    vk::DeviceAddress index_address() const;
    std::uint32_t index_stride() const;

  private:
    void update_bounds(std::span<Vertex const> vertices);
    std::array<glm::vec3, 2> bounds_{};
    vk::AccelerationStructureGeometryKHR acceleration_geometry() const;

    GpuBuffer vertices_;
    std::uint32_t vertex_count_;
    std::optional<GpuBuffer> indices_;
    GpuBuffer const *skin_indices_ = nullptr;

    GpuBuffer const &index_buffer() const { return skin_indices_ ? *skin_indices_ : *indices_; }

    std::uint32_t index_count_;
    vk::IndexType index_type_;
    mutable std::optional<AccelerationStructure> acceleration_structure_;
    mutable bool acceleration_initialized_ = false;
    bool has_tangents_ = false;
};

template <std::unsigned_integral T>
inline GpuMesh::GpuMesh(Device const &device, std::span<Vertex const> vertices,
                        std::span<T const> indices, UploadBatch *batch)
    : vertices_{device, vertices.size_bytes(),
                vk::BufferUsageFlagBits2::eVertexBuffer | vk::BufferUsageFlagBits2::eTransferDst |
                    vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                    vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
      vertex_count_{static_cast<std::uint32_t>(vertices.size())},
      indices_{std::in_place, device, (indices.size_bytes() + 3) & ~std::size_t{3},
               vk::BufferUsageFlagBits2::eIndexBuffer | vk::BufferUsageFlagBits2::eTransferDst |
                   vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                   vk::BufferUsageFlagBits2::eAccelerationStructureBuildInputReadOnlyKHR},
      index_count_(static_cast<std::uint32_t>(indices.size())),
      index_type_(vk::IndexTypeValue<T>::value),
      has_tangents_(!vertices.empty() && std::ranges::all_of(vertices, valid_tangent_frame))
{
    update_bounds(vertices);
    GpuBuffer staging_vertices{device, vertices.size_bytes(),
                               vk::BufferUsageFlagBits2::eTransferSrc,
                               vma::AllocationCreateFlagBits::eHostAccessSequentialWrite};
    staging_vertices.upload(std::as_bytes(vertices));

    GpuBuffer staging_indices{device, indices.size_bytes(), vk::BufferUsageFlagBits2::eTransferSrc,
                              vma::AllocationCreateFlagBits::eHostAccessSequentialWrite};
    staging_indices.upload(std::as_bytes(indices));

    if (vertex_count_ == 0 || index_count_ == 0 || index_count_ % 3 != 0 ||
        (index_type_ != vk::IndexType::eUint16 && index_type_ != vk::IndexType::eUint32))
        throw Error(
            "ray query meshes require nonempty indexed triangles with uint16/uint32 indices");
    auto const record = [&](vk::raii::CommandBuffer const &command_buffer) {
        command_buffer.copyBuffer(*staging_vertices.raii(), *vertices_.raii(),
                                  vk::BufferCopy{.size = vertices.size_bytes()});

        // The fence wait in one_time_submit only tells the CPU the copy is
        // done; it does not make the GPU's write visible to later GPU reads.
        // This barrier does: its second scope covers every later command on
        // the queue, including the vertex fetch in the frame loop's submits.
        vk::BufferMemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eVertexAttributeInput |
                            vk::PipelineStageFlagBits2::eComputeShader |
                            vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                            vk::PipelineStageFlagBits2::eFragmentShader,
            .dstAccessMask =
                vk::AccessFlagBits2::eVertexAttributeRead | vk::AccessFlagBits2::eShaderRead,
            .buffer = *vertices_.raii(),
            .offset = 0,
            .size = vk::WholeSize,
        };
        vk::DependencyInfo dependency;
        dependency.setBufferMemoryBarriers(barrier);
        command_buffer.pipelineBarrier2(dependency);

        command_buffer.copyBuffer(*staging_indices.raii(), *indices_->raii(),
                                  vk::BufferCopy{.size = indices.size_bytes()});

        vk::BufferMemoryBarrier2 barrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eIndexInput |
                            vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
                            vk::PipelineStageFlagBits2::eFragmentShader,
            .dstAccessMask = vk::AccessFlagBits2::eIndexRead | vk::AccessFlagBits2::eShaderRead,
            .buffer = *indices_->raii(),
            .offset = 0,
            .size = vk::WholeSize,
        };
        command_buffer.pipelineBarrier2(vk::DependencyInfo{}.setBufferMemoryBarriers(barrier2));
    };
    if (batch) {
        record(batch->commands);
        batch->staging.push_back(std::move(staging_vertices));
        batch->staging.push_back(std::move(staging_indices));
    }
    else {
        one_time_submit(device, record);
    }

    spdlog::debug("[GpuMesh] loaded {} vertices, {} indices", vertex_count_, index_count_);
}

} // namespace lc1
