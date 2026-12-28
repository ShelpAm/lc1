#include "capture.hpp"
#include "lc1/vk/resources/one-time-submit.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/gtc/packing.hpp>
#include <optional>

namespace tests::pbr {
void near(float actual, float expected, std::string const &message, float tolerance)
{
    check(std::isfinite(actual) &&
              std::abs(actual - expected) <= tolerance * std::max(1.0F, expected),
          message + ": got " + std::to_string(actual) + ", expected " + std::to_string(expected));
}

Capture capture(lc1::Device const &device, lc1::Renderer &renderer, lc1::FrameResources &frame,
                lc1::scene::FpsCamera &camera, lc1::scene::Scene const &scene, vk::Extent2D extent,
                lc1::OutputSettings settings, vk::Format format, lc1::TextFrameInput text,
                double *gpu_ms,
                std::function<void(lc1::CommandBuffer &, lc1::GpuImage const &)> const &overlay,
                double *cpu_ms)
{
    std::optional<vk::raii::QueryPool> timing;
    if (gpu_ms)
        timing.emplace(device.raii().createQueryPool(
            {.queryType = vk::QueryType::eTimestamp, .queryCount = 2}));
    lc1::GpuImage output{device,
                         format,
                         extent,
                         1,
                         vk::SampleCountFlagBits::e1,
                         vk::ImageUsageFlagBits::eColorAttachment |
                             vk::ImageUsageFlagBits::eTransferSrc,
                         vk::ImageAspectFlagBits::eColor};
    auto const ldr_bytes = vk::DeviceSize{extent.width} * extent.height * 4;
    // RGBA16F copies require an offset aligned to their 8-byte texel size.
    auto const hdr_offset = (ldr_bytes + 7) & ~vk::DeviceSize{7};
    auto readback = device.allocator().createBuffer(
        {.size = hdr_offset + ldr_bytes * 2, .usage = vk::BufferUsageFlagBits::eTransferDst},
        {.flags = vma::AllocationCreateFlagBits::eHostAccessRandom,
         .usage = vma::MemoryUsage::eAuto});
    camera.set_aspect_ratio(static_cast<float>(extent.width) / extent.height);
    lc1::one_time_submit(device, [&](lc1::CommandBuffer &wrapped) {
        auto const &commands = wrapped.raii();
        output.transition_layout(commands, vk::ImageLayout::eUndefined,
                                 vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::PipelineStageFlagBits2::eNone, {},
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite);
        if (timing) {
            commands.resetQueryPool(**timing, 0, 2);
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, **timing, 0);
        }
        auto const start = std::chrono::steady_clock::now();
        renderer.record(wrapped, frame, {&output.view(), extent}, scene, camera, settings, text);
        if (cpu_ms)
            *cpu_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count();
        if (overlay)
            overlay(wrapped, output);
        if (timing)
            commands.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, **timing, 1);
        output.transition_layout(commands, vk::ImageLayout::eColorAttachmentOptimal,
                                 vk::ImageLayout::eTransferSrcOptimal,
                                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                 vk::AccessFlagBits2::eColorAttachmentWrite,
                                 vk::PipelineStageFlagBits2::eCopy,
                                 vk::AccessFlagBits2::eTransferRead);
        vk::BufferImageCopy region{
            .imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .layerCount = 1},
            .imageExtent = {.width = extent.width, .height = extent.height, .depth = 1}};
        commands.copyImageToBuffer(*output.raii(), vk::ImageLayout::eTransferSrcOptimal, *readback,
                                   region);
        frame.attachments->hdr->transition_layout(
            commands, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferSrcOptimal,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
            vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead);
        region.bufferOffset = hdr_offset;
        commands.copyImageToBuffer(*frame.attachments->hdr->raii(),
                                   vk::ImageLayout::eTransferSrcOptimal, *readback, region);
        frame.attachments->hdr->transition_layout(
            commands, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
        vk::MemoryBarrier2 const host_barrier{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                              .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                              .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                                              .dstAccessMask = vk::AccessFlagBits2::eHostRead};
        commands.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(host_barrier));
    });
    if (timing) {
        std::array<std::uint64_t, 2> timestamps{};
        check(timing->getResults(0, 2, sizeof(timestamps), timestamps.data(), sizeof(std::uint64_t),
                                 vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait) ==
                  vk::Result::eSuccess,
              "GPU timestamps available after submission completion");
        *gpu_ms = static_cast<double>(timestamps[1] - timestamps[0]) *
                  device.raii_physical().getProperties().limits.timestampPeriod / 1e6;
    }
    Capture result{extent, std::vector<std::uint8_t>(ldr_bytes), {}};
    readback.getAllocation().copyToMemory(0, result.output.data(), ldr_bytes);
    std::vector<std::uint16_t> half(extent.width * extent.height * 4);
    readback.getAllocation().copyToMemory(hdr_offset, half.data(),
                                          half.size() * sizeof(std::uint16_t));
    for (std::size_t i = 0; i < half.size(); i += 4) {
        glm::vec4 color;
        for (int c = 0; c < 4; ++c) {
            color[c] = glm::unpackHalf1x16(half[i + c]);
            check(std::isfinite(color[c]), "nonfinite HDR pixel");
        }
        result.hdr.push_back(color);
    }
    return result;
}

Capture capture(lc1::Device const &device, lc1::Renderer &renderer, lc1::FrameResources &frame,
                lc1::scene::FpsCamera &camera, std::span<lc1::scene::Light const> lights,
                std::span<lc1::scene::Model const> draws, vk::Extent2D extent,
                lc1::OutputSettings settings, vk::Format format, lc1::TextFrameInput text)
{
    lc1::scene::Scene scene;
    for (auto const &light : lights)
        scene.add_light(light);
    for (auto const &draw : draws)
        scene.add_model(draw);
    return capture(device, renderer, frame, camera, scene, extent, settings, format, text);
}

float srgb(float value)
{
    return value <= 0.0031308F ? value * 12.92F : 1.055F * std::pow(value, 1.0F / 2.4F) - 0.055F;
}

void check_tone_map(Capture const &result, float exposure, bool encoded)
{
    for (std::size_t i = 0; i < result.hdr.size(); ++i)
        for (int c = 0; c < 3; ++c) {
            float const value = result.hdr[i][c] * exposure;
            float expected = value / (1.0F + value);
            if (encoded)
                expected = srgb(expected);
            near(result.output[i * 4 + c] / 255.0F, expected, "tone mapping after HDR resolve",
                 2.0F / 255);
        }
}

void save_capture(Capture const &result, std::string const &path)
{
    std::filesystem::create_directories("artifacts");
    std::ofstream image{path, std::ios::binary};
    image << "P6\n" << result.extent.width << ' ' << result.extent.height << "\n255\n";
    for (std::size_t i = 0; i < result.output.size(); i += 4)
        for (int channel = 0; channel < 3; ++channel)
            image.put(static_cast<char>(result.output[i + channel]));
    check(image.good(), "failed to save capture " + path);
}
} // namespace tests::pbr
