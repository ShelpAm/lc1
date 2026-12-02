#include "lc1/vk/render/frame-resources.hpp"

#include "frame-scene.hpp"

#include <algorithm>

namespace lc1 {

FrameResources::FrameResources(RayQueryScene ray_scene, std::unique_ptr<DescriptorHeap> heap,
                               GpuBuffer camera, GpuBuffer lights, GpuBuffer temporal,
                               GpuBuffer tone_map, GpuBuffer cloud)
    : ray_scene{std::move(ray_scene)}, descriptor_heap(std::move(heap)),
      descriptor_cache(std::make_unique<DescriptorHeapCache>(*descriptor_heap)),
      camera_buffer(std::move(camera)), lights_buffer(std::move(lights)),
      temporal_buffer(std::move(temporal)), tone_map_buffer(std::move(tone_map)),
      cloud_buffer(std::move(cloud))
{
}

void FrameResources::upload_uniforms(FrameScene const &scene)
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

    LightsData lights{.count = static_cast<std::uint32_t>(scene.lights.size()), .lights = {}};
    std::ranges::copy(scene.lights, lights.lights.begin());
    lights_buffer.upload(std::as_bytes(std::span{&lights, 1}));

    for (std::size_t i = 0; i < scene.draws.size(); ++i) {
        auto const &model = scene.draws[i].model_matrix;
        ObjectData const object{.model = model,
                                .normal_transform = glm::transpose(glm::inverse(model))};
        object_buffers[i].upload(std::as_bytes(std::span{&object, 1}));
    }
}

HeapIndex FrameResources::image_index(std::optional<HeapIndex> &slot, GpuImage const &image)
{
    if (slot)
        descriptor_heap->write_image(*slot, image);
    else
        slot = descriptor_heap->allocate_image(image);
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
