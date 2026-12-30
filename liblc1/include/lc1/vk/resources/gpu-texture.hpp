#pragma once

#include "lc1/vk/resources/gpu-image.hpp"

#include <cstdint>
#include <span>

namespace lc1 {

class Device;
struct Image;
struct UploadBatch;

enum class TextureColorSpace { Srgb, Linear };

// An uploaded image shared like GpuMesh: a hundred soldiers carrying the same
// banner sample one GpuTexture. A batched image becomes usable after the
// caller submits its transfer and the recorded barriers have executed.
class GpuTexture {
  public:
    // CPU pixels need not outlive this call. Without a batch, upload is synchronous.
    GpuTexture(Device const &device, Image const &pixels, TextureColorSpace color_space,
               UploadBatch *batch = nullptr);
    // Tightly packed RGBA8; also used for procedural and fallback textures.
    GpuTexture(Device const &device, vk::Extent2D extent, std::span<std::uint8_t const> pixels,
               TextureColorSpace color_space, UploadBatch *batch = nullptr);

    GpuTexture(GpuTexture const &) = delete;
    GpuTexture(GpuTexture &&) = default;
    GpuTexture &operator=(GpuTexture const &) = delete;
    GpuTexture &operator=(GpuTexture &&) = default;
    ~GpuTexture() = default;

    GpuImage const &image() const;
    TextureColorSpace color_space() const;

  private:
    GpuImage image_;
    TextureColorSpace color_space_;
};

} // namespace lc1
