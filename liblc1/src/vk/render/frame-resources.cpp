#include "lc1/vk/render/frame-resources.hpp"

#include "frame-scene.hpp"

#include <algorithm>

namespace lc1 {

template <typename T>
FrameResources::UniformTable<T>::UniformTable(Device const &device, DescriptorHeap &heap,
                                              std::uint32_t capacity)
    : stride{[&] {
          auto const alignment =
              device.raii_physical().getProperties().limits.minUniformBufferOffsetAlignment;
          return (sizeof(T) + alignment - 1) / alignment * alignment;
      }()},
      buffer{device, stride * std::max(1U, capacity),
             vk::BufferUsageFlagBits2::eUniformBuffer |
                 vk::BufferUsageFlagBits2::eShaderDeviceAddress,
             vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                 vma::AllocationCreateFlagBits::eMapped},
      mapped{static_cast<std::byte *>(buffer.mapped_address())}
{
    indices.reserve(capacity);
    for (std::uint32_t i = 0; i < capacity; ++i)
        indices.push_back(heap.allocate_buffer(buffer, i * stride, sizeof(T)));
}

FrameResources::FrameResources(Device const &device, std::uint32_t capacity,
                               std::unique_ptr<DescriptorHeap> heap, GpuBuffer camera,
                               GpuBuffer lights, GpuBuffer temporal, GpuBuffer tone_map,
                               GpuBuffer cloud)
    : ray_scene{device, capacity}, descriptor_heap(std::move(heap)),
      descriptor_cache(std::make_unique<DescriptorHeapCache>(*descriptor_heap)),
      camera_buffer(std::move(camera)), lights_buffer(std::move(lights)),
      temporal_buffer(std::move(temporal)), tone_map_buffer(std::move(tone_map)),
      cloud_buffer(std::move(cloud)), frames{device, *descriptor_heap, capacity},
      objects{device, *descriptor_heap, capacity}, materials{device, *descriptor_heap, capacity},
      material_indices(capacity)
{
}

void FrameResources::upload_ray_geometry(Device const &device, FrameScene const &scene)
{
    struct RayGeometry {
        vk::DeviceAddress vertices;
        vk::DeviceAddress indices;
        HeapIndex object;
        HeapIndex material;
        std::uint32_t index_stride;
        std::uint32_t padding = 0;
    };

    static_assert(sizeof(RayGeometry) == 32);
    // Ray hits read the packed vertex stream through scalar device pointers.
    static_assert(sizeof(Vertex) == 60 && offsetof(Vertex, normal) == 12 &&
                  offsetof(Vertex, color) == 24 && offsetof(Vertex, uv) == 36);

    if (!ray_geometry)
        ray_geometry.emplace(device,
                             std::max(std::size_t{1}, objects.indices.size()) * sizeof(RayGeometry),
                             vk::BufferUsageFlagBits2::eStorageBuffer |
                                 vk::BufferUsageFlagBits2::eShaderDeviceAddress,
                             vma::AllocationCreateFlagBits::eHostAccessSequentialWrite);
    // TLAS custom indices refer to the original draw list, including gaps.
    std::vector<RayGeometry> geometry(scene.draws.size());
    for (auto i : ray_scene.draw_indices()) {
        auto const &mesh = *scene.draws[i].mesh;
        geometry[i] = {mesh.vertex_address(), mesh.index_address(), objects.indices[i],
                       material_indices[i], mesh.index_stride()};
    }
    if (!geometry.empty())
        ray_geometry->upload(std::as_bytes(std::span{geometry}));
}

void FrameResources::upload_uniforms(Device const &device, FrameScene const &scene)
{
    CameraData const camera{
        .view = scene.camera.view_matrix(),
        .proj = scene.camera.projection_matrix(),
        .position = glm::vec4{scene.camera.position(), 1.0F},
        .fog_radiance = scene.fog ? glm::vec4{scene.fog->radiance, 1} : glm::vec4{0},
        .fog_distances =
            scene.fog ? glm::vec4{scene.fog->start, scene.fog->end, 0, 0} : glm::vec4{0},
    };
    camera_buffer.upload(std::as_bytes(std::span{&camera, 1}));

    LightsData lights{.count = static_cast<std::uint32_t>(scene.lights.size()),
                      .shadow_count = static_cast<std::uint32_t>(scene.shadow_lights().size()),
                      .lights = {}};
    if (lights.count > cluster_threshold) {
        if (!cluster_masks)
            cluster_masks.emplace(device,
                                  cluster_columns * cluster_rows * cluster_slices *
                                      (max_num_lights / 32) * sizeof(std::uint32_t),
                                  vk::BufferUsageFlagBits2::eStorageBuffer |
                                      vk::BufferUsageFlagBits2::eShaderDeviceAddress);
        lights.clusters = cluster_masks->device_address();
    }
    std::ranges::copy(scene.lights, lights.lights.begin());
    lights_buffer.upload(
        std::as_bytes(std::span{&lights, 1})
            .first(offsetof(LightsData, lights) + scene.lights.size() * sizeof(scene::Light)));

    if (scene.water_field && uploaded_field != scene.water_field) {
        auto bytes = std::as_bytes(std::span(scene.water_field->cells));
        if (!field_buffer || field_buffer->size() < bytes.size())
            field_buffer.emplace(device, bytes.size(),
                                 vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                                     vk::BufferUsageFlagBits2::eStorageBuffer,
                                 vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                                     vma::AllocationCreateFlagBits::eMapped);
        field_buffer->upload(bytes);
        uploaded_field = scene.water_field;
    }
    std::size_t water_index = 0;
    for (std::size_t i = 0; i < scene.draws.size(); ++i) {
        auto const &model = scene.draws[i].model_matrix;
        ObjectData object{.model = model, .normal_transform = glm::transpose(glm::inverse(model))};
        auto const &draw = scene.draws[i];
        if (auto const &water = draw.water; water.grid && !draw.outside_view) {
            auto bytes = std::as_bytes(std::span{water.grid->samples});
            // Each slot owns its mapped buffers until its fence signals. Layers
            // of a chunk share the same column data.
            if (!water_index || water_buffers[water_index - 1].uploaded != water.grid) {
                auto allocate = [&] {
                    return GpuBuffer{device, bytes.size(),
                                     vk::BufferUsageFlagBits2::eShaderDeviceAddress |
                                         vk::BufferUsageFlagBits2::eStorageBuffer,
                                     vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                                         vma::AllocationCreateFlagBits::eMapped};
                };
                if (water_index == water_buffers.size())
                    water_buffers.push_back({allocate(), {}});
                auto &slot = water_buffers[water_index++];
                if (slot.uploaded != water.grid) {
                    if (slot.buffer.size() < bytes.size())
                        slot.buffer = allocate();
                    slot.buffer.upload(bytes);
                    slot.uploaded = water.grid;
                }
            }
            object.water_address = water_buffers[water_index - 1].buffer.device_address();
            object.water_pitch = WaterGrid::pitch;
            object.water_layers =
                static_cast<std::uint32_t>(water.grid->samples.size() / WaterGrid::stride);
            object.water_layer = water.layer;
            object.regional_water = water.grid->regional;
            object.water_blend = water.blend;
            object.water_time = water.time;
        }
        objects.write(i, object);
    }
    objects.flush(scene.draws.size());
}

HeapIndex FrameResources::image_index(std::optional<HeapIndex> &slot, GpuImage const &image)
{
    if (slot)
        descriptor_heap->write_image(*slot, image, vk::ImageLayout::eShaderReadOnlyOptimal);
    else
        slot = descriptor_heap->allocate_image(image, vk::ImageLayout::eShaderReadOnlyOptimal);
    return *slot;
}

HeapIndex FrameResources::sampler_index(std::optional<HeapIndex> &slot,
                                        vk::SamplerCreateInfo const &info)
{
    if (slot)
        descriptor_heap->write_sampler(*slot, info);
    else
        slot = descriptor_heap->allocate_sampler(info);
    return *slot;
}

} // namespace lc1
