#pragma once
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/resources/render-target.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
struct ImGuiContext;

namespace lc1 {
class Window;
class VulkanLoader;
class Instance;
class Device;

namespace app {
class ImGuiLayer {
  public:
    ImGuiLayer(Window const &window, VulkanLoader const &loader, Instance const &instance,
               Device const &device, std::filesystem::path const &asset_root);
    ~ImGuiLayer();
    ImGuiLayer(ImGuiLayer const &) = delete;
    ImGuiLayer &operator=(ImGuiLayer const &) = delete;
    // Format stays fixed for this layer. Caller drains the GPU before changing the
    // swapchain. True invalidates texture IDs; registered images must outlive the backend.
    bool prepare_swapchain(vk::Format format, std::uint32_t min_image_count,
                           std::uint32_t image_count);
    std::uint64_t register_texture(vk::ImageView image);
    void begin_frame();
    void end_frame();
    static void draw(CommandBuffer &commands, RenderTarget const &target,
                     vk::AttachmentLoadOp load);
    void add_pass(RenderGraph &graph, RenderTarget const &target);

  private:
    // Non-null borrows; Application keeps these alive until after this layer dies.
    VulkanLoader const *loader_;
    Instance const *instance_;
    Device const *device_;
    std::unique_ptr<ImGuiContext, void (*)(ImGuiContext *)> context_;
    std::uint32_t image_count_ = 0;
};
} // namespace app
} // namespace lc1
