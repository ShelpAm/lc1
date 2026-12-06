#include "application.hpp"

#include "lc1/error.hpp"
#include "lc1/game-clock.hpp"
#include "lc1/utf8-path.hpp"
#include "lc1/vk/presentation/swapchain-policy.hpp"
#include "lc1/vk/render/render-graph.hpp"

#include <rfl/yaml.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <string_view>
#include <thread>
#include <utility>

namespace lc1::app {
namespace {

ApplicationConfig read_config(int argc, char const *const *argv)
{
    std::filesystem::path path = "runtime/config.yaml";
    if (argc > 1) {
        if (std::string_view{argv[1]} != "--config-file")
            fail("unknown argument: {}; expected --config-file PATH", argv[1]);
        if (argc < 3 || std::string_view{argv[2]}.empty() ||
            std::string_view{argv[2]}.starts_with("--"))
            fail("--config-file requires a path");
        if (argc > 3)
            fail("unexpected argument: {}; expected --config-file PATH", argv[3]);
        path = argv[2];
    }

    struct ConfigFile {
        std::string enable_validation;
        std::int64_t local_player;
        std::string device_filter;

        struct GameConfig {
            std::string asset_root;
            std::string dialog_root;
            std::string save_root;
            std::string default_save;
            std::string ui_settings_file;
        } game_config;
    };

    std::ifstream stream{path};
    if (!stream.is_open())
        fail("cannot open config file {}", path.string());
    auto const loaded = rfl::yaml::read<ConfigFile, rfl::NoOptionals, rfl::NoExtraFields>(stream);
    if (!loaded)
        fail("cannot read config file {}: {}", path.string(), loaded.error().what());
    auto const &config = *loaded;
    if (config.local_player <= 0 || !std::in_range<std::uint32_t>(config.local_player))
        fail("config file {}: local_player must be a nonzero 32-bit unsigned ID", path.string());

    bool enable_validation;
    if (config.enable_validation == "auto") {
#ifdef NDEBUG
        enable_validation = false;
#else
        enable_validation = true;
#endif
    }
    else if (config.enable_validation == "true" || config.enable_validation == "false") {
        enable_validation = config.enable_validation == "true";
    }
    else {
        fail("config file {}: enable_validation must be auto, true or false", path.string());
    }

    auto const &game = config.game_config;
    if (game.asset_root.empty() || game.dialog_root.empty() || game.save_root.empty() ||
        game.ui_settings_file.empty())
        fail("config file {}: game_config paths must not be empty", path.string());

    spdlog::info("[app] config={} validation={} local_player={} save={}", path.string(),
                 enable_validation, config.local_player, game.default_save);
    return {
        .enable_validation = enable_validation,
        .local_player = PlayerId{static_cast<std::uint32_t>(config.local_player)},
        .game_config =
            {
                .asset_root = path_from_utf8(game.asset_root),
                .dialog_root = path_from_utf8(game.dialog_root),
                .initial_save_directory =
                    Save::slot_directory(path_from_utf8(game.save_root), game.default_save),
                .ui_settings_file = path_from_utf8(game.ui_settings_file),
            },
        .device_filter = config.device_filter,
    };
}

constexpr double event_wait_timeout_seconds = 0.1;

Instance make_instance(VulkanLoader const &loader, Window const &window, bool enable_validation)
{
    auto extensions = window.required_instance_extensions();
    std::vector<char const *> layers;
    if (enable_validation) {
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    Instance instance{loader, std::move(extensions), std::move(layers)};
    if (enable_validation)
        instance.setup_debug_messenger();
    return instance;
}

std::optional<uint32_t> find_graphics_present_family(vk::raii::PhysicalDevice const &device,
                                                     vk::SurfaceKHR surface)
{
    auto const families = device.getQueueFamilyProperties();
    for (uint32_t i = 0; i < static_cast<uint32_t>(families.size()); ++i) {
        if (!(families[i].queueFlags & vk::QueueFlagBits::eGraphics) ||
            !(families[i].queueFlags & vk::QueueFlagBits::eCompute))
            continue;
        if (device.getSurfaceSupportKHR(i, surface) == vk::False) {
            continue;
        }
        return i;
    }
    return std::nullopt;
}

int score_device(vk::PhysicalDeviceType type)
{
    switch (type) {
    case vk::PhysicalDeviceType::eDiscreteGpu:
        return 300;
    case vk::PhysicalDeviceType::eIntegratedGpu:
        return 200;
    case vk::PhysicalDeviceType::eVirtualGpu:
        return 100;
    default:
        return 50;
    }
}

struct PickedDevice {
    vk::raii::PhysicalDevice *device;
    std::uint32_t queue_family;
};

PickedDevice pick_physical_device(std::vector<vk::raii::PhysicalDevice> &devices,
                                  vk::SurfaceKHR surface, std::string_view device_filter)
{
    PickedDevice best{.device = nullptr, .queue_family = 0};
    int best_score = -1; // negative means nothing has been picked yet

    for (auto &device : devices) {
        auto const props = device.getProperties();

        // llvmpipe is enumerated as a real physical device here, and nothing
        // reorders devices for us: VK_LAYER_NV_optimus is dormant unless
        // __NV_PRIME_RENDER_OFFLOAD=1 is set, and VK_LAYER_MESA_device_select
        // only filters. Excluding CPU outright is what stops this game from
        // silently rendering on the CPU rasterizer.
        if (props.deviceType == vk::PhysicalDeviceType::eCpu)
            continue;
        if (props.apiVersion < vk::ApiVersion14)
            continue;
        if (!std::string_view{props.deviceName.data()}.contains(device_filter))
            continue;

        auto const family = find_graphics_present_family(device, surface);
        if (!family)
            continue;

        int const score = score_device(props.deviceType);
        if (score > best_score) {
            best_score = score;
            best = {.device = &device, .queue_family = *family};
        }
    }

    // best_score, not the handle, says whether anything was picked: a raii
    // wrapper offers no null-handle comparison.
    if (best_score < 0) {
        if (!device_filter.empty()) {
            fail("device_filter \"{}\" matched no usable device", device_filter);
        }
        fail("no suitable Vulkan 1.4 device found (need a non-CPU device with "
             "ray query, acceleration structures, buffer device address, all requested features, "
             "and a graphics+compute+present queue family)");
    }
    return best;
}

Device make_device(Instance const &instance, Surface const &surface, std::string_view device_filter)
{
    DeviceRequirements requirements{
        .vulkan_version = vk::ApiVersion14,
        .extensions =
            {
                vk::KHRSwapchainExtensionName,

                vk::KHRAccelerationStructureExtensionName,
                vk::KHRRayQueryExtensionName,

                vk::KHRDeferredHostOperationsExtensionName,

                vk::EXTDescriptorHeapExtensionName,
                vk::KHRShaderUntypedPointersExtensionName,

                vk::EXTShaderObjectExtensionName,
            },
        .features =
            {
                &vk::PhysicalDeviceFeatures::sampleRateShading,
                &vk::PhysicalDeviceFeatures::samplerAnisotropy,
                // Slang loads heap acceleration-structure addresses as 64-bit integers.
                &vk::PhysicalDeviceFeatures::shaderInt64,
                &vk::PhysicalDeviceVulkan11Features::shaderDrawParameters,
                &vk::PhysicalDeviceVulkan12Features::bufferDeviceAddress,
                &vk::PhysicalDeviceVulkan13Features::synchronization2,
                &vk::PhysicalDeviceVulkan13Features::dynamicRendering,
                &vk::PhysicalDeviceVulkan14Features::maintenance5,
                &vk::PhysicalDeviceAccelerationStructureFeaturesKHR::accelerationStructure,
                &vk::PhysicalDeviceRayQueryFeaturesKHR::rayQuery,
                &vk::PhysicalDeviceDescriptorHeapFeaturesEXT::descriptorHeap,
                &vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR::shaderUntypedPointers,
                &vk::PhysicalDeviceShaderObjectFeaturesEXT::shaderObject,
            },
    };
    auto [devices, unavailable_reasons] = filter_physical_devices(instance, requirements);
    if (devices.empty())
        fail("no Vulkan physical device meets the requirements");
    for (auto const &[dev, reasons] : unavailable_reasons) {
        spdlog::info("device {} unavailable, reasons:", dev);
        for (auto const &reason : reasons)
            spdlog::info("\t- {}", reason);
    }
    auto picked = pick_physical_device(devices, surface.raii(), device_filter);
    return Device{instance, std::move(*picked.device), picked.queue_family, requirements};
}

OutputSettings output_settings(vk::Format format)
{
    return {.exposure = 2.0F,
            .encoding = format == vk::Format::eR8G8B8A8Unorm || format == vk::Format::eB8G8R8A8Unorm
                            ? OutputEncoding::Srgb
                            : OutputEncoding::Linear};
}

} // namespace

Application::Application(int argc, char const *const *argv)
    : config_(read_config(argc, argv)),
      graphics_settings_file_(config_.game_config.ui_settings_file.parent_path() /
                              "graphics-settings.yaml"),
      graphics_presets_(read_graphics_presets("runtime/graphics-presets.yaml")),
      graphics_settings_(read_graphics_settings(graphics_settings_file_,
                                                graphics_presets_.at(default_graphics_preset))),
      graphics_draft_(graphics_settings_), window_{1280, 720, "lc1"},
      instance_{make_instance(loader_, window_, config_.enable_validation)},
      surface_{instance_, window_},
      device_{make_device(instance_, surface_, config_.device_filter)},
      surface_format_{
          pick_surface_format(device_.raii_physical().getSurfaceFormatsKHR(surface_.raii())),
      },
      renderer_{device_,
                {surface_format_.format},
                std::min(device_.max_sample_count(), vk::SampleCountFlagBits::e4)},
      preview_renderer_{device_, output_settings(surface_format_.format).encoding},
      simulation_{
          std::make_unique<GameSimulation>(Save{config_.game_config.initial_save_directory},
                                           config_.game_config.dialog_root / "catalog.yaml",
                                           config_.game_config.asset_root),
      },
      game_{
          std::make_unique<GameSession>(device_, config_.game_config.asset_root, *simulation_,
                                        config_.game_config.initial_save_directory,
                                        output_settings(surface_format_.format), &window_,
                                        config_.local_player, renderer_.cloud_settings(),
                                        config_.game_config.ui_settings_file),
      },
      frame_object_capacity_(game_->world_presentation().object_capacity()),
      frame_loop_(std::make_unique<FrameLoop<ApplicationFrame>>(
          device_,
          [this] {
              return ApplicationFrame{renderer_.make_frame_resources(frame_object_capacity_), {}};
          })),
      imgui_(window_, loader_, instance_, device_, config_.game_config.asset_root)
{
    renderer_.apply_settings(graphics_settings_);
    spdlog::info("[graphics] settings_file={} render_scale={} msaa={} shadows={} ddgi={} "
                 "clouds={} bloom={} vsync={} fps_limit={}",
                 graphics_settings_file_.string(), graphics_settings_.render_scale,
                 graphics_settings_.msaa, graphics_settings_.shadows, graphics_settings_.ddgi,
                 graphics_settings_.clouds, graphics_settings_.bloom, graphics_settings_.vsync,
                 graphics_settings_.fps_limit);
    spdlog::info("[world] WASD: walk, wheel: zoom, Shift: run, Y: camera lock, Space: "
                 "recenter, M: first-person/oblique view, left click: swing weapon, Esc: quit");
    spdlog::info("[showcase] F4: lighting, "
                 "F5: pause motion, PageUp/PageDown: exposure");
}

bool Application::prepare_swapchain()
{
    // Consume every resize event, even when recreation is already pending.
    bool const framebuffer_resized = window_.take_resize_event();
    recreate_requested_ = recreate_requested_ || framebuffer_resized;
    if (swapchain_ && !recreate_requested_)
        return true;

    auto const caps = device_.raii_physical().getSurfaceCapabilitiesKHR(surface_.raii());
    auto const framebuffer = window_.framebuffer_extent();
    vk::Extent2D extent{};
    if (!compute_extent({.width = framebuffer.width, .height = framebuffer.height}, caps,
                        &extent)) {
        // Keep creation/recreation pending. Bounded waits also observe shutdown
        // signals when no further window event arrives.
        window_.wait_events(event_wait_timeout_seconds);
        return false;
    }

    auto const modes = device_.raii_physical().getSurfacePresentModesKHR(surface_.raii());
    SwapchainConfig const config{
        .surface_format = surface_format_,
        .present_mode =
            graphics_settings_.vsync ? vk::PresentModeKHR::eFifo : pick_present_mode(modes),
        .min_image_count = pick_image_count(caps),
        .composite_alpha = pick_composite_alpha(caps.supportedCompositeAlpha),
    };
    if (swapchain_)
        swapchain_->recreate(config, extent);
    else
        swapchain_.emplace(device_, surface_, config, extent);
    if (imgui_.prepare_swapchain(swapchain_->format(), config.min_image_count,
                                 static_cast<std::uint32_t>(swapchain_->images().size())))
        preview_texture_ = imgui_.register_texture(*preview_renderer_.image().view());
    recreate_requested_ = false;
    game_->set_aspect_ratio(static_cast<float>(extent.width) / static_cast<float>(extent.height));
    return true;
}

void Application::save_game(std::filesystem::path const &directory)
{
    try {
        Save::write(directory, simulation_->save_data().get());
        game_->save_completed(directory);
    }
    catch (Error const &error) {
        spdlog::error("[save] {}", error.diagnostic());
        game_->save_failed(std::format("Save failed: {}", error.what()));
    }
    catch (std::exception const &error) {
        spdlog::error("[save] {}", error.what());
        game_->save_failed(std::format("Save failed: {}", error.what()));
    }
}

void Application::load_game(std::filesystem::path const &directory)
{
    // Drain all slots before creating uploads or releasing any resources borrowed by a frame.
    device_.wait_idle();
    try {
        auto simulation = std::make_unique<GameSimulation>(
            Save{directory}, config_.game_config.dialog_root / "catalog.yaml",
            config_.game_config.asset_root);
        auto next = std::make_unique<GameSession>(
            device_, config_.game_config.asset_root, *simulation, directory,
            game_->world_presentation().output(), &window_, config_.local_player,
            renderer_.cloud_settings(), config_.game_config.ui_settings_file);
        auto const capacity = next->world_presentation().object_capacity();
        auto frames = std::make_unique<FrameLoop<ApplicationFrame>>(device_, [&] {
            return ApplicationFrame{renderer_.make_frame_resources(capacity), {}};
        });
        auto const extent = window_.framebuffer_extent();
        if (extent.height != 0)
            next->set_aspect_ratio(static_cast<float>(extent.width) /
                                   static_cast<float>(extent.height));
        next->resume_loaded();
        renderer_.reset_history();
        // Old per-frame snapshots must die before the session resources they borrow.
        frame_loop_.reset();
        game_ = std::move(next);
        simulation_ = std::move(simulation);
        frame_loop_ = std::move(frames);
        frame_object_capacity_ = capacity;
    }
    catch (Error const &error) {
        spdlog::error("[load] {}", error.diagnostic());
        game_->load_failed(std::format("Load failed: {}", error.what()));
    }
    catch (vk::SystemError const &) {
        throw;
    }
    catch (std::exception const &error) {
        spdlog::error("[load] {}", error.what());
        game_->load_failed(std::format("Load failed: {}", error.what()));
    }
}

void Application::run_loop(std::function<bool()> const &stop_requested)
{
    Stopwatch stopwatch;
    // Construct once; FrameLoop invokes the callback synchronously and never retains it.
    FrameLoop<ApplicationFrame>::RecordCallback const record = [this](CommandBuffer &command_buffer,
                                                                      ApplicationFrame &frame,
                                                                      RenderTarget const &target) {
        auto &resources = frame.world;
        auto const &presentation = game_->world_presentation();
        auto const &camera = game_->player_view().camera();
        // Text items own their strings and remain alive until graph.execute() returns.
        TextFrameInput const text{
            .font = &presentation.font(),
            .world = presentation.world_labels(camera),
            .screen =
                game_->ui().screen_labels(game_->world(), game_->player_id(), presentation.font(),
                                          window_.framebuffer_extent(), presentation.location()),
        };
        if (auto const request = game_->ui().character_preview()) {
            auto preview =
                request->resource
                    ? presentation.item_preview(*request->resource, request->yaw, request->zoom)
                    : presentation.character_preview(request->character, request->yaw,
                                                     request->zoom);
            preview_renderer_.record(command_buffer, frame.preview, preview);
        }
        RenderGraph graph;
        renderer_.add_passes(graph, resources, target, presentation.scene(), camera,
                             presentation.output(), text);
        imgui_.add_pass(graph, target);
        if (auto result = graph.compile(); !result)
            fail("Cannot compile frame render graph: {}", result.error());
        graph.execute(command_buffer);
    };

    while (!game_->quit_requested() && !stop_requested()) {
        auto const frame_started = std::chrono::steady_clock::now();
        window_.poll_events();

        if (auto directory = game_->take_save_request()) {
            save_game(*directory);
            stopwatch.tick();
        }
        if (auto directory = game_->take_load_request()) {
            load_game(*directory);
            stopwatch.tick(); // Do not feed loading time to camera/presentation.
        }

        // Recreate only at the top of a frame, before acquiring an image.
        if (!prepare_swapchain()) {
            game_->release_controls();
            continue;
        }

        imgui_.begin_frame();

        auto const delta_seconds = stopwatch.tick();
        game_->update(delta_seconds, window_.input(), preview_texture_);
        if (game_->quit_requested())
            break;
        if (game_->ui().settings_open() &&
            graphics_settings_ui(graphics_draft_, graphics_settings_, graphics_presets_,
                                 static_cast<unsigned>(renderer_.sample_count()))) {
            save_graphics_settings(graphics_settings_file_, graphics_draft_);
            device_.wait_idle();
            recreate_requested_ |= graphics_settings_.vsync != graphics_draft_.vsync;
            graphics_settings_ = graphics_draft_;
            renderer_.apply_settings(graphics_settings_);
            stopwatch.tick();
        }
        auto const required_capacity = game_->world_presentation().object_capacity();
        if (required_capacity > frame_object_capacity_) {
            device_.wait_idle();
            auto const capacity = std::max(
                required_capacity, std::min(Renderer::max_object_capacity,
                                            frame_object_capacity_ + frame_object_capacity_ / 4));
            frame_loop_ = std::make_unique<FrameLoop<ApplicationFrame>>(device_, [&] {
                return ApplicationFrame{renderer_.make_frame_resources(capacity), {}};
            });
            frame_object_capacity_ = capacity;
        }

        imgui_.end_frame();

        switch (frame_loop_->draw_frame(*swapchain_, record)) {
        case FrameResult::Ok:
            break;
        case FrameResult::RecreateRequested:
            recreate_requested_ = true;
            break;
        case FrameResult::SurfaceLost:
            fail("VK_ERROR_SURFACE_LOST_KHR: the presentation surface is gone "
                 "and is not recoverable in this milestone");
        }
        if (graphics_settings_.fps_limit != 0)
            std::this_thread::sleep_until(
                frame_started + std::chrono::duration<double>(1.0 / graphics_settings_.fps_limit));
    }
}

void Application::run(std::function<bool()> const &stop_requested)
{
    try {
        run_loop(stop_requested);
    }
    catch (...) {
        // Another frame slot may still reference the game's meshes/materials.
        device_.wait_idle();
        throw;
    }
    device_.wait_idle();
}

} // namespace lc1::app
