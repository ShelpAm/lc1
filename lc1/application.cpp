#include "application.hpp"
#include "config.hpp"
#include "logging.hpp"
#include "main.hpp"

#include "lc1/error.hpp"
#include "lc1/stop-watch.hpp"
#include "lc1/utf8-path.hpp"
#include "lc1/vk/presentation/swapchain-policy.hpp"
#include "lc1/vk/render/render-graph.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <string_view>
#include <thread>
#include <utility>

namespace lc1::app {
namespace {

ApplicationConfig read_config(int argc, char const *const *argv)
{
    std::filesystem::path path = "runtime/client/config.yaml";
    std::optional<Endpoint> remote;
    std::optional<CharacterId> character;
    bool has_config = false;
    for (int i = 1; i < argc; i += 2) {
        std::string_view option = argv[i];
        if (i + 1 >= argc || std::string_view{argv[i + 1]}.empty() ||
            std::string_view{argv[i + 1]}.starts_with("--"))
            throw Error("{} requires a value", option);
        std::string_view value = argv[i + 1];
        if (option == "--config-file" && !has_config) {
            path = argv[i + 1];
            has_config = true;
        }
        else if (option == "--connect" && !remote) {
            remote = Endpoint::parse(value);
        }
        else if (option == "--character" && !character) {
            auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, character.emplace().value);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !character->value)
                throw Error("invalid character {}", value);
        }
        else
            throw Error("unknown or repeated argument: {}", option);
    }

    if (!remote)
        throw Error("expected --connect IP:PORT (use make cs to start both)");

    struct ConfigFile {
        LoggingConfig logging;
        std::string enable_validation;
        rfl::DefaultVal<std::int64_t> local_player{}; // Accept and ignore the legacy setting.
        std::string device_filter;

        struct GameConfig {
            std::string asset_root;
            std::string presentation_root;
            std::string ui_settings_file;
        } game_config;
    };

    auto const config = read_yaml<ConfigFile>(path);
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
        throw Error("config file {}: enable_validation must be auto, true or false", path.string());
    }

    auto const &game = config.game_config;
    if (game.asset_root.empty() || game.presentation_root.empty() || game.ui_settings_file.empty())
        throw Error("config file {}: game_config paths must not be empty", path.string());

    configure_logging(config.logging);
    spdlog::info("[app] config={} validation={} remote={}:{}", path.string(), enable_validation,
                 remote->address, remote->port);
    return {
        .enable_validation = enable_validation,
        .performance = config.logging.performance,
        .character = character,
        .remote = *remote,
        .client =
            {
                .asset_root = path_from_utf8(game.asset_root),
                .presentation_root = path_from_utf8(game.presentation_root),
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
            throw Error("device_filter \"{}\" matched no usable device", device_filter);
        }
        throw Error(
            "no suitable Vulkan 1.4 device found (need a non-CPU device with "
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
                &vk::PhysicalDeviceFeatures::shaderStorageImageReadWithoutFormat,
                &vk::PhysicalDeviceFeatures::shaderStorageImageWriteWithoutFormat,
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
    for (auto const &[dev, reasons] : unavailable_reasons) {
        spdlog::debug("device {} unavailable, reasons:", dev);
        for (auto const &reason : reasons)
            spdlog::debug("\t- {}", reason);
    }
    if (devices.empty())
        throw Error("no Vulkan physical device meets the requirements");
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

void run(int argc, char const *const *argv, std::function<bool()> const &stop_requested)
{
    Application application{argc, argv};
    application.run(stop_requested);
}

Application::Application(int argc, char const *const *argv)
    : config_(read_config(argc, argv)),
      graphics_settings_file_(config_.client.ui_settings_file.parent_path() /
                              "graphics-settings.yaml"),
      graphics_presets_(read_graphics_presets("runtime/client/graphics-presets.yaml")),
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
      imgui_(window_, loader_, instance_, device_, config_.client.asset_root)
{
    renderer_.apply_settings(graphics_settings_);
    spdlog::info("[graphics] gpu={} settings_file={} render_scale={} msaa={} sample_shading={} "
                 "shadows={} ddgi={} "
                 "clouds={} bloom={} vsync={} fps_limit={}",
                 device_.raii_physical().getProperties().deviceName.data(),
                 graphics_settings_file_.string(), graphics_settings_.render_scale,
                 graphics_settings_.msaa, graphics_settings_.sample_shading,
                 graphics_settings_.shadows, graphics_settings_.ddgi, graphics_settings_.clouds,
                 graphics_settings_.bloom, graphics_settings_.vsync, graphics_settings_.fps_limit);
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
    if (game_)
        game_->set_aspect_ratio(static_cast<float>(extent.width) /
                                static_cast<float>(extent.height));
    return true;
}

std::unique_ptr<GameSession> Application::make_session(std::function<bool()> const &stop_requested)
{
    GameClient client{config_.remote, "runtime/server", "runtime/server/dialogs/catalog.yaml"};
    GameUi ui(config_.client.ui_settings_file, false);
    WorldNames names{locale_path(ui.language())};
    window_.set_cursor_captured(false);
    window_.set_title(ui.text().menu.choose_character);
    selection_frames_ = std::make_unique<FrameLoop<std::monostate>>(
        device_, false, [] { return std::monostate{}; });
    std::optional<CharacterId> pending;
    if (config_.character) {
        auto first = client.presentation_snapshot();
        auto const &chosen = first.character(*config_.character);
        if (!chosen.dead && !first.controlled(*config_.character)) {
            pending = config_.character;
            client.transfer_control(*pending);
        }
    }
    bool joined = false;
    while (!stop_requested() && !window_.should_close()) {
        auto start = std::chrono::steady_clock::now();
        window_.poll_events();
        auto frame = client.presentation_snapshot();
        if (frame.players.contains(client.player_id())) {
            joined = true;
            break;
        }
        if (pending && (frame.controlled(*pending) || frame.character(*pending).dead))
            pending.reset();
        if (!prepare_swapchain())
            continue;
        imgui_.begin_frame();
        auto actions = ui.choose_character(frame, names, pending);
        imgui_.end_frame();
        if (actions.quit || window_.input().pressed(Key::Escape))
            break;
        if (actions.control_target) {
            pending = actions.control_target;
            client.transfer_control(*pending);
        }
        frame_result(selection_frames_->draw_frame(
            *swapchain_, [](CommandBuffer &commands, std::monostate &, RenderTarget const &target) {
                ImGuiLayer::draw(commands, target, vk::AttachmentLoadOp::eClear);
            }));
        std::this_thread::sleep_until(start + std::chrono::milliseconds{16});
    }
    device_.wait_idle();
    selection_frames_.reset();
    if (!joined)
        return {};
    auto session = std::make_unique<GameSession>(
        device_, config_.client.asset_root, config_.client.presentation_root, std::move(client),
        std::nullopt, output_settings(surface_format_.format), &window_, renderer_.cloud_settings(),
        std::move(ui));
    auto const extent = window_.framebuffer_extent();
    if (extent.height != 0)
        session->set_aspect_ratio(static_cast<float>(extent.width) / extent.height);
    session->resume_loaded();
    return session;
}

void Application::frame_result(FrameResult result)
{
    switch (result) {
    case FrameResult::Ok:
        break;
    case FrameResult::RecreateRequested:
        recreate_requested_ = true;
        break;
    case FrameResult::SurfaceLost:
        throw Error("VK_ERROR_SURFACE_LOST_KHR: the presentation surface is gone "
                    "and is not recoverable in this milestone");
    }
}

void Application::run_loop(std::function<bool()> const &stop_requested)
{
    game_ = make_session(stop_requested);
    if (!game_)
        return;
    frame_object_capacity_ = game_->world_presentation().object_capacity();
    frame_loop_ =
        std::make_unique<FrameLoop<ApplicationFrame>>(device_, config_.performance, [this] {
            return ApplicationFrame{renderer_.make_frame_resources(frame_object_capacity_), {}};
        });
    Stopwatch stopwatch;
    bool preview_was_open = false;
    auto log_settings = [&] {
        auto const &s = graphics_settings_;
        spdlog::debug("[graphics] scale={} msaa={} sample_shading={} shadows={} shadow_samples={} "
                      "shadow_filter={} "
                      "ddgi={} gi_rays={} gi_update_divisor={} clouds={} cloud_view_steps={} "
                      "cloud_light_steps={} bloom={} vsync={} fps_limit={}",
                      s.render_scale, s.msaa, s.sample_shading, s.shadows, s.shadow_samples,
                      s.shadow_filter, s.ddgi, s.gi_rays, s.gi_update_divisor, s.clouds,
                      s.cloud_view_steps, s.cloud_light_steps, s.bloom, s.vsync, s.fps_limit);
    };
    if (config_.performance)
        log_settings();
    // Construct once; FrameLoop invokes the callback synchronously and never retains it.
    FrameLoop<ApplicationFrame>::RecordCallback const record =
        [this](CommandBuffer &command_buffer, ApplicationFrame &frame, RenderTarget const &target) {
            auto &resources = frame.world;
            auto const &presentation = game_->world_presentation();
            auto const &camera = game_->player_view().camera();
            // Text items own their strings and remain alive until graph.execute() returns.
            TextFrameInput const text{
                .font = &presentation.font(),
                .world = presentation.world_labels(camera, game_->ui().language()),
                .screen = game_->ui().screen_labels(game_->world(), game_->player_id(),
                                                    presentation, window_.framebuffer_extent()),
            };
            if (auto const request = game_->ui().character_preview()) {
                auto preview =
                    request->resource
                        ? presentation.item_preview(*request->resource, request->yaw, request->zoom)
                        : presentation.character_preview(request->character, request->yaw,
                                                         request->zoom);
                command_buffer.timing_context("preview");
                preview_renderer_.record(command_buffer, frame.preview, preview);
            }
            command_buffer.timing_context("main");
            RenderGraph graph;
            renderer_.add_passes(graph, resources, target, presentation.scene(), camera,
                                 presentation.output(), text);
            imgui_.add_pass(graph, target);
            if (auto result = graph.compile(); !result)
                throw Error("Cannot compile frame render graph: {}", result.error());
            graph.execute(command_buffer);
        };

    while (!game_->quit_requested() && !stop_requested()) {
        auto const frame_started = std::chrono::steady_clock::now();
        window_.poll_events();

        // Recreate only at the top of a frame, before acquiring an image.
        if (!prepare_swapchain()) {
            game_->release_controls();
            continue;
        }

        imgui_.begin_frame();

        auto const delta_seconds = stopwatch.tick();
        static_cast<void>(game_->update(delta_seconds, window_.input(), preview_texture_));
        if (game_->quit_requested())
            break;
        bool const preview_open = game_->ui().character_preview().has_value();
        if (preview_open != preview_was_open) {
            if (config_.performance)
                spdlog::debug("[preview] {}", preview_open ? "opened" : "closed");
            preview_was_open = preview_open;
        }
        if (game_->ui().settings_open() &&
            graphics_settings_ui(graphics_draft_, graphics_settings_, graphics_presets_,
                                 static_cast<unsigned>(renderer_.sample_count()),
                                 game_->ui().text().graphics)) {
            save_graphics_settings(graphics_settings_file_, graphics_draft_);
            auto const apply_started = std::chrono::steady_clock::now();
            if (config_.performance)
                spdlog::debug("[graphics] applying settings");
            device_.wait_idle();
            auto const idle_finished = std::chrono::steady_clock::now();
            recreate_requested_ |= graphics_settings_.vsync != graphics_draft_.vsync;
            graphics_settings_ = graphics_draft_;
            renderer_.apply_settings(graphics_settings_);
            if (config_.performance) {
                log_settings();
                spdlog::debug(
                    "[graphics] applied idle_ms={:.2f} rebuild_ms={:.2f}",
                    std::chrono::duration<double, std::milli>(idle_finished - apply_started)
                        .count(),
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                              idle_finished)
                        .count());
            }
            stopwatch.tick();
        }
        // Streaming may consume the reserved grass slots without requiring a larger frame.
        auto const &presentation = game_->world_presentation();
        if (presentation.scene().draw_count() > frame_object_capacity_) {
            device_.wait_idle();
            auto const capacity =
                std::max(presentation.object_capacity(),
                         std::min(Renderer::max_object_capacity,
                                  frame_object_capacity_ + frame_object_capacity_ / 4));
            frame_loop_ =
                std::make_unique<FrameLoop<ApplicationFrame>>(device_, config_.performance, [&] {
                    return ApplicationFrame{renderer_.make_frame_resources(capacity), {}};
                });
            frame_object_capacity_ = capacity;
        }

        imgui_.end_frame();

        frame_result(frame_loop_->draw_frame(*swapchain_, record));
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
