#pragma once
#include "lc1/vk/render/renderer.hpp"
#include <optional>

namespace lc1 {
struct CharacterPreview;

namespace app {
class CharacterPreviewRenderer {
  public:
    struct Frame {
        std::optional<FrameResources> resources;
        std::uint32_t capacity = 0;
    };

    CharacterPreviewRenderer(Device const &device, OutputEncoding encoding);
    // Called only after the owning frame slot's fence completes.
    void record(CommandBuffer &commands, Frame &frame, CharacterPreview const &preview);

    GpuImage const &image() const { return image_; }

  private:
    Renderer renderer_;
    GpuImage image_;
    OutputEncoding encoding_;
    bool initialized_ = false;
};
} // namespace app
} // namespace lc1
