// Fixed-step offscreen benchmark using the checkout's server save and two fenced slots.
// Settle the requested view without advancing simulation before warm-up.
#include "../lc1/graphics-settings.hpp"
#include "lc1/game/camera/oblique-camera-controller.hpp"
#include "lc1/game/player/player-view.hpp"
#include "lc1/game/session/save.hpp"
#include "lc1/game/world/game-world.hpp"
#include "lc1/game/world/world-presentation.hpp"
#include "lc1/platform/window.hpp"
#include "lc1/vk/core/instance.hpp"
#include "lc1/vk/core/loader.hpp"
#include "lc1/vk/presentation/surface.hpp"
#include "lc1/vk/render/render-graph.hpp"
#include "lc1/vk/render/renderer.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include "render-device.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

double milliseconds(Clock::duration duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

struct Options {
    std::string preset = lc1::app::default_graphics_preset;
    std::string view = "player";
    std::string capture;
    vk::Extent2D extent{1920, 1080};
    unsigned warmup = 60;
    unsigned frames = 300;
};

Options read_options(std::span<char *const> arguments)
{
    Options options;
    auto const number = [](std::string_view text) {
        unsigned value = 0;
        auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size() || value == 0)
            throw lc1::Error("expected a positive integer, got {}", text);
        return value;
    };
    for (std::size_t i = 1; i + 1 < arguments.size(); i += 2) {
        std::string_view const name{arguments[i]};
        std::string_view const value{arguments[i + 1]};
        if (name == "--preset")
            options.preset = value;
        else if (name == "--view")
            options.view = value;
        else if (name == "--capture")
            options.capture = value;
        else if (name == "--width")
            options.extent.width = number(value);
        else if (name == "--height")
            options.extent.height = number(value);
        else if (name == "--warmup")
            options.warmup = number(value);
        else if (name == "--frames")
            options.frames = number(value);
        else
            throw lc1::Error("unknown option {}", name);
    }
    if (arguments.size() % 2 == 0)
        throw lc1::Error("usage: lc1_frame_benchmark [--preset NAME] [--view "
                         "player|first-person|street|overview|aerial|away|pan] "
                         "[--width N] [--height N] [--warmup N] [--frames N] [--capture FILE.ppm]");
    return options;
}

struct Series {
    std::string_view name;
    std::vector<double> samples;

    void print()
    {
        std::ranges::sort(samples);
        double sum = 0;
        for (auto const sample : samples)
            sum += sample;
        auto const at = [&](double quantile) {
            auto const rank = std::ceil(quantile * static_cast<double>(samples.size()));
            return samples[static_cast<std::size_t>(rank) - 1];
        };
        std::println("{:<14} mean {:8.3f}  median {:8.3f}  p95 {:8.3f}  p99 {:8.3f} ms", name,
                     sum / static_cast<double>(samples.size()), at(0.5), at(0.95), at(0.99));
    }
};

void run(Options const &options)
{
    auto const presets = lc1::app::read_graphics_presets("runtime/client/graphics-presets.yaml");
    auto const settings = presets.at(options.preset);
    bool const validate = std::getenv("LC1_VALIDATION") != nullptr;

    lc1::VulkanLoader loader;
    lc1::Window window{64, 64, "lc1 frame benchmark"};
    glfwHideWindow(window.handle());
    auto extensions = window.required_instance_extensions();
    std::vector<char const *> layers;
    if (validate) {
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    lc1::Instance instance{loader, std::move(extensions), std::move(layers)};
    if (validate)
        instance.setup_debug_messenger();
    lc1::Surface surface{instance, window};
    auto const device = lc1::test::make_render_device(instance, *surface.raii());
    auto const valid_bits =
        device.raii_physical().getQueueFamilyProperties()[device.queue_family()].timestampValidBits;
    if (!valid_bits)
        throw lc1::Error("benchmark requires GPU timestamps on the rendering queue");
    auto const timestamp_mask = ~std::uint64_t{0} >> (64 - valid_bits);
    auto const memory = [&](std::string_view stage) {
        auto const heaps = device.allocator().getHeapBudgets();
        auto const properties = device.raii_physical().getMemoryProperties();
        for (std::size_t i = 0; i < heaps.size(); ++i) {
            auto const &stats = heaps[i].statistics;
            bool const local = static_cast<bool>(properties.memoryHeaps[i].flags &
                                                 vk::MemoryHeapFlagBits::eDeviceLocal);
            std::println("VMA {} heap {} {}: {} allocations, {:.2f} MiB live, {:.2f} MiB reserved",
                         stage, i, local ? "device-local" : "nonlocal", stats.allocationCount,
                         static_cast<double>(stats.allocationBytes) / 1048576,
                         static_cast<double>(stats.blockBytes) / 1048576);
        }
    };

    auto const load_started = Clock::now();
    lc1::GameWorld world{
        lc1::Save{"runtime/server/saves/01", std::vector<lc1::SerializedPlayer>{{1, 1}}},
        "runtime/server/dialogs/catalog.yaml", "runtime/server"};
    auto const world_loaded = Clock::now();
    auto snapshot = lc1::capture_world(world);
    lc1::WorldPresentation presentation{device,
                                        "runtime/client/assets",
                                        "runtime/client/presentation",
                                        world.continent(),
                                        snapshot,
                                        {.exposure = 2, .encoding = lc1::OutputEncoding::Srgb},
                                        lc1::PlayerId{1},
                                        world.dialogs().catalog()};
    lc1::Renderer renderer{device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e4};
    renderer.apply_settings(settings);
    renderer.cloud_settings().enabled = true;
    auto const presentation_loaded = Clock::now();
    std::println("load: world {:.0f} ms, presentation {:.0f} ms, {} draw capacity",
                 milliseconds(world_loaded - load_started),
                 milliseconds(presentation_loaded - world_loaded), presentation.object_capacity());

    memory("loaded");
    auto const player_position = snapshot.player(lc1::PlayerId{1}).pose.position();
    lc1::PlayerView player_view{world.continent(), player_position};
    auto const aspect =
        static_cast<float>(options.extent.width) / static_cast<float>(options.extent.height);
    player_view.set_aspect_ratio(aspect);
    lc1::scene::FpsCamera fixed_camera;
    fixed_camera.set_zfar(128000);
    fixed_camera.set_aspect_ratio(aspect);
    fixed_camera.set_fov_y(65);
    if (options.view == "street") {
        fixed_camera.set_position({1, 2.2F, 82});
        fixed_camera.look_at({-9, 4, 120});
    }
    else if (options.view == "overview") {
        fixed_camera.set_position({24, 32, 86});
        fixed_camera.look_at({-2, 2, 133});
    }
    else if (options.view == "aerial") {
        lc1::ObliqueCameraController oblique{{52.23F, 0.F, 54.48F}};
        oblique.set_height_limits(2500.F, 2500.F);
        oblique.apply(fixed_camera);
    }
    else if (options.view == "away") {
        fixed_camera.set_position({0, 3, 5});
        fixed_camera.look_at({0, 2, -35});
    }
    else if (options.view == "first-person")
        player_view.toggle(snapshot.player(lc1::PlayerId{1}).pose);
    else if (options.view == "pan")
        fixed_camera.set_position({1, 4, 80});
    else if (options.view != "player") {
        throw lc1::Error("unknown view {}", options.view);
    }

    auto const &camera = options.view == "player" || player_view.first_person()
                             ? player_view.camera()
                             : fixed_camera;
    auto const update_presentation = [&](float delta, bool measured) {
        auto const &pose = snapshot.player(lc1::PlayerId{1}).pose;
        if (!player_view.first_person())
            player_view.update_camera(delta, pose, {}, snapshot.trees, snapshot.ore_nodes,
                                      &snapshot.terrain);
        lc1::WorldPresentationInput const input{
            .first_person = player_view.first_person(),
            .map_focus = options.view == "player" ? player_view.map_focus() : std::nullopt,
            .camera_position =
                player_view.first_person() ? pose.eye_position() : camera.position()};
        if (!presentation.update(delta, input)) {
            if (measured)
                throw lc1::Error("terrain streaming resumed during measurement");
            auto const deadline = Clock::now() + std::chrono::seconds{30};
            do {
                if (Clock::now() >= deadline)
                    throw lc1::Error("benchmark terrain did not settle within 30 seconds");
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            } while (!presentation.update(0, input));
        }
        if (player_view.first_person())
            player_view.update_camera(delta, pose, presentation.observer_eye_transform());
        presentation.update_listener(camera);
    };
    auto const settle_started = Clock::now();
    update_presentation(0, false);
    auto capacity = presentation.object_capacity();
    std::println("terrain settled in {:.0f} ms, {} draws, {} draw capacity",
                 milliseconds(Clock::now() - settle_started), presentation.scene().draw_count(),
                 capacity);

    struct Slot {
        std::optional<lc1::FrameResources> resources;
        lc1::GpuImage output;
        vk::raii::CommandPool pool;
        lc1::CommandBuffer commands;
        vk::raii::Fence fence;
        vk::raii::QueryPool timestamps;
        bool pending = false;
        bool measured = false;
    };

    std::vector<Slot> slots;
    slots.reserve(2);
    for (int i = 0; i < 2; ++i) {
        auto pool = device.raii().createCommandPool(
            {.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
             .queueFamilyIndex = device.queue_family()});
        vk::raii::CommandBuffers buffers{device.raii(),
                                         {.commandPool = *pool, .commandBufferCount = 1}};
        slots.push_back({renderer.make_frame_resources(capacity),
                         lc1::GpuImage{device, vk::Format::eR8G8B8A8Unorm, options.extent, 1,
                                       vk::SampleCountFlagBits::e1,
                                       vk::ImageUsageFlagBits::eColorAttachment |
                                           vk::ImageUsageFlagBits::eTransferSrc,
                                       vk::ImageAspectFlagBits::eColor},
                         std::move(pool), lc1::CommandBuffer{std::move(buffers.front())},
                         device.raii().createFence({}),
                         device.raii().createQueryPool(
                             {.queryType = vk::QueryType::eTimestamp, .queryCount = 2})});
    }

    constexpr float step = 1.0F / 60.0F;
    std::array series{Series{"frame", {}},  Series{"render cpu", {}}, Series{"simulation", {}},
                      Series{"update", {}}, Series{"record", {}},     Series{"gpu", {}}};
    auto &[frame_series, cpu_series, simulation_series, update_series, record_series, gpu_series] =
        series;
    for (auto &entry : series)
        entry.samples.reserve(options.frames);
    auto const properties = device.raii_physical().getProperties();
    std::println("device {} driver {}", properties.deviceName.data(), properties.driverVersion);
    auto const period = properties.limits.timestampPeriod;
    auto const finish = [&](Slot &slot) {
        if (!slot.pending)
            return;
        if (device.raii().waitForFences(*slot.fence, vk::True, 10'000'000'000ULL) !=
            vk::Result::eSuccess)
            throw lc1::Error("benchmark frame did not complete");
        std::array<std::uint64_t, 2> times{};
        if (slot.timestamps.getResults(0, 2, sizeof(times), times.data(), sizeof(std::uint64_t),
                                       vk::QueryResultFlagBits::e64) != vk::Result::eSuccess)
            throw lc1::Error("benchmark timestamps are unavailable");
        if (slot.measured)
            gpu_series.samples.push_back(
                static_cast<double>((times[1] - times[0]) & timestamp_mask) * period / 1e6);
        slot.pending = false;
    };
    auto const drain = [&] {
        for (auto &slot : slots)
            finish(slot);
    };
    unsigned growths = 0;
    auto previous = snapshot;
    auto current = snapshot;
    auto const total = std::uint64_t{options.warmup} + options.frames;
    Clock::time_point start;
    try {
        for (std::uint64_t index = 0; index < total; ++index) {
            if (index == options.warmup) {
                drain();
                start = Clock::now();
            }
            bool const measured = index >= options.warmup;
            auto const simulation_started = Clock::now();
            // The game advances this on its own 60 Hz thread; it is timed separately.
            world.update(step, {});
            previous = std::move(current);
            current = lc1::capture_world(world);
            auto const frame_started = Clock::now();
            auto &slot = slots[index % slots.size()];
            finish(slot);
            auto const cpu_started = Clock::now();
            snapshot = lc1::interpolate_world(previous, current, 0.5F);
            if (options.view == "pan") {
                auto const angle = static_cast<float>(index) * step;
                fixed_camera.look_at(fixed_camera.position() +
                                     glm::vec3{std::sin(angle), -0.05F, std::cos(angle)});
            }
            update_presentation(step, measured);
            auto const required = presentation.object_capacity();
            if (required > capacity) {
                // Match Application::run_loop. Collect every in-flight timestamp before
                // replacing either slot, even when the scene grows during measurement.
                drain();
                capacity = std::max(required, std::min(lc1::Renderer::max_object_capacity,
                                                       capacity + capacity / 4));
                for (auto &frame : slots)
                    frame.resources.emplace(renderer.make_frame_resources(capacity));
                ++growths;
            }
            auto const update_finished = Clock::now();
            slot.commands.reset();
            slot.commands.begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit);
            auto const &commands = slot.commands.raii();
            commands.resetQueryPool(*slot.timestamps, 0, 2);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, *slot.timestamps, 0);
            slot.output.transition_layout(
                commands, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eMemoryWrite,
                vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite);
            renderer.record(slot.commands, *slot.resources, {&slot.output.view(), options.extent},
                            presentation.scene(), camera, presentation.output(),
                            {.font = &presentation.font(),
                             .world = presentation.world_labels(camera, lc1::Language::English),
                             .screen = {}});
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, *slot.timestamps,
                                     1);
            slot.commands.end();
            vk::CommandBufferSubmitInfo const command{.commandBuffer = *commands};
            device.raii().resetFences(*slot.fence);
            device.raii_queue().submit2(vk::SubmitInfo2{}.setCommandBufferInfos(command),
                                        *slot.fence);
            slot.pending = true;
            slot.measured = measured;
            auto const frame_finished = Clock::now();
            if (measured) {
                simulation_series.samples.push_back(
                    milliseconds(frame_started - simulation_started));
                frame_series.samples.push_back(milliseconds(frame_finished - simulation_started));
                cpu_series.samples.push_back(milliseconds(frame_finished - cpu_started));
                update_series.samples.push_back(milliseconds(update_finished - cpu_started));
                record_series.samples.push_back(milliseconds(frame_finished - update_finished));
            }
        }
        drain();
    }
    catch (...) {
        // A failed update or recording can leave the other frame in flight.
        device.wait_idle();
        throw;
    }
    auto const elapsed = milliseconds(Clock::now() - start);
    for (auto const &entry : series)
        if (entry.samples.size() != options.frames)
            throw lc1::Error("missing samples for {}", entry.name);
    std::println("final {} draws, {} draw capacity, {} growths", presentation.scene().draw_count(),
                 capacity, growths);
    std::println("throughput {:.2f} frames/s ({:.3f} ms/frame including simulation and drain)",
                 1000.0 * options.frames / elapsed, elapsed / options.frames);
    memory("rendered");

    std::println("view {} preset '{}' {}x{} warmup {} frames {} validation {}", options.view,
                 options.preset, options.extent.width, options.extent.height, options.warmup,
                 options.frames, validate);
    for (auto &entry : series)
        entry.print();

    if (!options.capture.empty()) {
        auto &slot = slots[(total - 1) % slots.size()];
        auto const bytes = vk::DeviceSize{options.extent.width} * options.extent.height * 4;
        auto readback = device.allocator().createBuffer(
            {.size = bytes, .usage = vk::BufferUsageFlagBits::eTransferDst},
            {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
             .usage = vma::MemoryUsage::eAuto});
        lc1::one_time_submit(device, [&](vk::raii::CommandBuffer const &commands) {
            slot.output.transition_layout(
                commands, vk::ImageLayout::eColorAttachmentOptimal,
                vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eAllCommands,
                vk::AccessFlagBits2::eMemoryWrite, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
            commands.copyImageToBuffer(
                *slot.output.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                vk::BufferImageCopy{
                    .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                         .layerCount = 1},
                    .imageExtent = {options.extent.width, options.extent.height, 1}});
        });
        std::vector<char> pixels(bytes);
        readback.getAllocation().copyToMemory(0, pixels.data(), bytes);
        std::vector<char> rgb;
        rgb.reserve(bytes / 4 * 3);
        for (std::size_t pixel = 0; pixel < pixels.size(); pixel += 4)
            rgb.insert(rgb.end(), pixels.begin() + pixel, pixels.begin() + pixel + 3);
        std::ofstream file{options.capture, std::ios::binary};
        file << "P6\n" << options.extent.width << ' ' << options.extent.height << "\n255\n";
        file.write(rgb.data(), static_cast<std::streamsize>(rgb.size()));
        if (!file)
            throw lc1::Error("cannot write {}", options.capture);
    }
    device.wait_idle();
}
} // namespace

int main(int argc, char **argv)
{
    try {
        run(read_options({argv, static_cast<std::size_t>(argc)}));
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
