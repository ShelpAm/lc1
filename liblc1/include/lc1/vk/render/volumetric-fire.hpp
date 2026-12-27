#pragma once

#include "lc1/vk/render/graphics-shaders.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/resources/gpu-buffer.hpp"

#include <optional>

namespace lc1 {
class CommandBuffer;
class Device;
struct FrameResources;

namespace scene {
class FpsCamera;
class Scene;
} // namespace scene

// One local-space simulation shared by the visible flames. The graphics queue
// advances the field between reads, including across frame slots.
class VolumetricFire {
  public:
    // Blend over the resolved scene (including the optional sky) before Bloom.
    bool add_passes(RenderGraph &graph, Device const &device, FrameResources &resources,
                    vk::Extent2D render_extent, RenderGraph::SampledAttachment const &background,
                    scene::FpsCamera const &camera, scene::Scene const &input);

    void reset_history() noexcept { field_.reset(); }

  private:
    struct Field {
        explicit Field(Device const &device);
        void advance(CommandBuffer &cmd, double seconds);

        ShaderObject solver;
        GraphicsShaders shaders;
        GpuBuffer flow, temporary, pressure, divergence, sparks, logs;
        std::optional<double> previous;
        double fraction = 0;
        std::uint32_t tick = 0;
    };

    std::optional<Field> field_;
};
} // namespace lc1
