#include "character-preview-renderer.hpp"
#include "lc1/game/world/world-presentation.hpp"

namespace lc1::app {
CharacterPreviewRenderer::CharacterPreviewRenderer(Device const &device, OutputEncoding encoding)
    : renderer_(device, {vk::Format::eR8G8B8A8Unorm}, vk::SampleCountFlagBits::e1),
      image_(device, vk::Format::eR8G8B8A8Unorm, vk::Extent2D{512, 768}, 1,
             vk::SampleCountFlagBits::e1,
             vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
             vk::ImageAspectFlagBits::eColor),
      encoding_(encoding)
{
}

void CharacterPreviewRenderer::record(CommandBuffer &command_buffer, Frame &frame,
                                      CharacterPreview const &preview)
{
    auto const &scene = preview.scene;
    auto const count = static_cast<std::uint32_t>(scene.draw_count());
    if (!frame.resources || count > frame.capacity) {
        frame.resources.reset();
        frame.resources.emplace(renderer_.make_frame_resources(count));
        frame.capacity = count;
    }
    image_.transition_layout(
        command_buffer.raii(),
        initialized_ ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eUndefined,
        vk::ImageLayout::eColorAttachmentOptimal,
        initialized_ ? vk::PipelineStageFlagBits2::eFragmentShader
                     : vk::PipelineStageFlagBits2::eNone,
        initialized_ ? vk::AccessFlagBits2::eShaderSampledRead : vk::AccessFlagBits2::eNone,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite);
    renderer_.record(command_buffer, *frame.resources, {&image_.view(), image_.extent()}, scene,
                     preview.camera,
                     {.exposure = 1.2F,
                      .bloom_strength = 0,
                      .encoding = encoding_,
                      .transparent_background = true});
    image_.transition_layout(
        command_buffer.raii(), vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead);
    initialized_ = true;
}
} // namespace lc1::app
