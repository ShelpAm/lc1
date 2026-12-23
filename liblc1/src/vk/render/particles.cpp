#include "lc1/scene/camera.hpp"
#include "lc1/vk/render/renderer.hpp"
#include "lc1/vk/resources/command-buffer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>

namespace lc1 {
void Renderer::record_particles(CommandBuffer &commands, FrameResources &resources,
                                scene::FpsCamera const &camera,
                                std::span<scene::Particle const> particles,
                                std::optional<scene::DistanceFog> const &fog, float mist)
{
    if (particles.empty())
        return;

    struct SortKey {
        float depth;
        std::size_t index;
    };

    std::vector<SortKey> ordered;
    ordered.reserve(particles.size());
    auto const forward = camera.forward();
    auto const transform = camera.view_projection_matrix();
    auto const right = glm::abs(transform * glm::vec4{camera.right(), 0});
    auto const up = glm::abs(transform * glm::vec4{camera.up(), 0});
    for (std::size_t i = 0; i < particles.size(); ++i) {
        auto const &particle = particles[i];
        // A rotated unit quad reaches sqrt(2)/2 of the full width or height.
        // Use the full dimensions as a conservative margin, including the W term.
        auto const clip = transform * glm::vec4{particle.position, 1};
        auto const margin = right * particle.size.x + up * particle.size.y;
        if (std::abs(clip.x) > clip.w + margin.x + margin.w ||
            std::abs(clip.y) > clip.w + margin.y + margin.w)
            continue;
        ordered.push_back({glm::dot(particle.position, forward), i});
    }
    if (ordered.empty())
        return;
    std::ranges::stable_sort(ordered, std::greater{}, &SortKey::depth);

    struct Instance {
        glm::vec4 center_width;
        glm::vec4 color_alpha;
        glm::vec4 height_rotation;
    };

    static_assert(sizeof(Instance) == 48);
    auto const bytes = sizeof(Instance) * ordered.size();
    auto &instances = resources.particle_instances;
    if (!instances || instances->size() < bytes)
        instances.emplace(*device_, std::bit_ceil(bytes),
                          vk::BufferUsageFlagBits2::eShaderDeviceAddress,
                          vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                              vma::AllocationCreateFlagBits::eMapped);
    auto *dst = static_cast<std::byte *>(instances->mapped_address());
    for (auto const &key : ordered) {
        auto const &particle = particles[key.index];
        auto radiance = particle.radiance;
        if (fog) {
            float const amount = glm::smoothstep(
                fog->start, fog->end, glm::distance(camera.position(), particle.position));
            radiance = glm::mix(radiance, fog->radiance, amount);
        }
        Instance const instance{
            {particle.position, particle.size.x},
            {radiance, particle.mist ? std::min(1.F, mist * particle.opacity) : particle.opacity},
            {particle.spark ? -particle.size.y : particle.size.y, particle.rotation, 0, 0}};
        std::memcpy(dst, &instance, sizeof(instance));
        dst += sizeof(instance);
    }
    instances->flush(0, bytes);

    struct PushData {
        glm::mat4 transform;
        glm::vec4 right;
        glm::vec4 up;
        vk::DeviceAddress instances;
    };

    static_assert(offsetof(PushData, instances) == 96 && sizeof(PushData) == 104);
    PushData const data{transform,
                        {camera.right(), 0},
                        {camera.up(), 0},
                        resources.particle_instances->device_address()};
    particle_shaders_.bind_to_command_buffer(commands);
    set_graphics_state(commands.raii(), particle_state_);
    commands.push_data(std::span{&data, 1});
    commands.raii().draw(6, static_cast<std::uint32_t>(ordered.size()), 0, 0);
}
} // namespace lc1
