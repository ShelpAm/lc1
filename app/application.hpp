#pragma once

#include "graphics-settings.hpp"
#include "lc1/vk/render/renderer.hpp"

#include "lc1/game/session/game-session.hpp"
#include "lc1/game/session/save.hpp"

#include "lc1/game/actions.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/vk/core/device.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/frame_loop.hpp"
#include "lc1/vk/presentation/surface.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lc1::app {

struct ApplicationConfig {
    bool enable_validation;
    PlayerId local_player;

    struct GameConfig {
        std::filesystem::path asset_root;
        std::filesystem::path dialog_root;
        std::filesystem::path initial_save_directory;
        std::filesystem::path ui_settings_file;
    };

    GameConfig game_config;
    std::string device_filter;
};

// Owns platform/graphics lifetime and the local simulation. GameSession borrows the
// simulation and owns presentation and in-session UI.
class Application {
  public:
    Application(int argc, char const *const *argv);

    Application(Application const &) = delete;
    Application &operator=(Application const &) = delete;
    Application(Application &&) = delete;
    Application &operator=(Application &&) = delete;

    ~Application();

    // Drains the GPU on both normal and exceptional exits, before any member dies.
    void run(std::function<bool()> const &stop_requested);

  private:
    bool prepare_swapchain();
    void load_game(std::filesystem::path const &directory);
    void save_game(std::filesystem::path const &directory);
    void init_imgui_vulkan(std::uint32_t min_image_count);
    void run_loop(std::function<bool()> const &stop_requested);

    ApplicationConfig config_;
    std::filesystem::path graphics_settings_file_;
    GraphicsPresets graphics_presets_;
    GraphicsSettings graphics_settings_;
    GraphicsSettings graphics_draft_;

    // Declaration order is the lifetime contract: the loader dies last, Window
    // outlives the surface, and all GPU objects die before Device/Instance.
    VulkanLoader loader_;
    Window window_;
    Instance instance_;
    Surface surface_;
    Device device_;
    vk::SurfaceFormatKHR const surface_format_;
    std::optional<Swapchain> swapchain_;
    Renderer renderer_;
    Renderer preview_renderer_;
    std::optional<GpuImage> preview_image_;
    std::uint64_t preview_texture_ = 0;
    bool preview_initialized_ = false;

    struct ApplicationFrame {
        FrameResources world;
        std::optional<FrameResources> preview;
        std::uint32_t preview_capacity = 0;
    };

    // The frame factory sizes GPU resources from the session's current draw count.
    // Keep the session alive until all frame resources have been destroyed.
    std::unique_ptr<GameSimulation> simulation_;
    std::unique_ptr<GameSession> game_;
    std::uint32_t frame_object_capacity_;
    std::unique_ptr<FrameLoop<ApplicationFrame>> frame_loop_;
    bool recreate_requested_ = false;
    std::uint32_t imgui_image_count_ = 0;
};

} // namespace lc1::app
