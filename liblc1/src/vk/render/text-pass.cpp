#include "lc1/vk/render/text-pass.hpp"

#include "lc1/error.hpp"
#include "lc1/text/text-layout.hpp"
#include "lc1/vk/core/device.hpp"
#include "lc1/vk/render/frame-resources.hpp"
#include "lc1/vk/resources/command-buffer.hpp"
#include "lc1/vk/resources/gpu-font.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace lc1 {
namespace {

// Text is rebuilt from scratch every frame; a frame needing more than this is a
// bug, not a larger font.
constexpr std::size_t max_vertices = 1U << 16;

} // namespace

TextPass::TextPass(Device const &device, vk::SampleCountFlagBits samples)
    : device_{&device}, shaders_{device, "shaders/text.spv"},
      world_state_{
          .vertex_input = VertexInput::Mesh,
          .samples = samples,
          .depth_test = true,
          .blend = true,
      },
      screen_state_{
          .vertex_input = VertexInput::Mesh,
          .samples = vk::SampleCountFlagBits::e1,
          .depth_test = false,
          .blend = true,
      }
{
}

void TextPass::draw_world(CommandBuffer &commands, FrameResources &resources, GpuFont const &font,
                          std::span<WorldTextItem const> items)
{
    if (items.empty())
        return;
    auto const &atlas = font.atlas();
    vertices_.clear();
    for (auto const &item : items) {
        auto const metrics = text::measure_text(atlas, item.text, item.line_height);
        // `line_height` is the first line's ascent-to-descent box, so a line keeps
        // the size the caller asked for whatever the face's own em is.
        auto target_line_height = item.line_height;
        if (item.max_width > 0.0F && metrics.width > 0.0F)
            target_line_height *= std::min(1.0F, item.max_width / metrics.width);
        text::append_text(vertices_, atlas, item.text,
                          {
                              .origin = item.center,
                              .line_height = target_line_height,
                              .color = item.color,
                              .center_x = true,
                              .normal = item.normal,
                              .mipmapped = true,
                          });
    }
    upload_and_draw(commands, resources, resources.world_text_vertices, font,
                    {.camera_index = resources.camera_index}, world_state_);
}

void TextPass::draw_screen(CommandBuffer &commands, FrameResources &resources, vk::Extent2D extent,
                           GpuFont const &font, std::span<ScreenTextItem const> items)
{
    if (items.empty())
        return;
    auto const &atlas = font.atlas();
    vertices_.clear();
    for (auto const &item : items) {
        // Screen positions use a top-left origin; append_text lays out from a
        // top-left corner in the bottom-left pixel space this pass transforms.
        auto const origin_y = static_cast<float>(extent.height) - item.position.y;
        text::TextPlacement const placement{
            .origin = {item.position.x, origin_y, 0.0F},
            .line_height = item.line_height,
            .color = item.color,
            .center_x = item.center_x,
            .max_width = item.max_width,
            .visible_codepoints = item.visible_codepoints,
        };
        if (item.shadow_offset > 0) {
            auto shadow = placement;
            shadow.origin += glm::vec3{item.shadow_offset, -item.shadow_offset, 0};
            shadow.color = glm::vec3{0};
            text::append_text(vertices_, atlas, item.text, shadow);
        }
        text::append_text(vertices_, atlas, item.text, placement);
    }
    // Pixels with the origin at the bottom-left corner to clip space. The negative
    // height is what keeps `up` pointing up under this pass's positive viewport,
    // mirroring the scene's negative-height viewport over a y-up world.
    upload_and_draw(commands, resources, resources.screen_text_vertices, font,
                    {.screen_scale = {2.F / extent.width, -2.F / extent.height}}, screen_state_);
}

void TextPass::upload_vertices(CommandBuffer &commands, FrameResources &resources,
                               std::optional<GpuBuffer> &buffer, GpuFont const &font, PushData push)
{
    auto const bytes = std::span<Vertex const>{vertices_}.size_bytes();
    if (bytes == 0)
        return;
    if (vertices_.size() > max_vertices)
        throw Error("text needs {} vertices, over the {} supported", vertices_.size(),
                    max_vertices);

    if (!buffer || buffer->size() < bytes) {
        // The slot fence was waited before recording, so the previous buffer has
        // no uses left.
        buffer.emplace(*device_, bytes, vk::BufferUsageFlagBits2::eVertexBuffer,
                       vma::AllocationCreateFlagBits::eHostAccessSequentialWrite);
    }
    buffer->upload(std::as_bytes(std::span<Vertex const>{vertices_}));

    auto &heap = *resources.descriptor_heap;
    commands.bind_descriptor_heap(heap);
    push.atlas_index = resources.image_index(resources.font_atlas_index, font.texture().image());
    push.sampler_index = resources.sampler_index(resources.font_sampler_index, font.sampler_info());
    commands.push_data(std::span{&push, 1});

    shaders_.bind_to_command_buffer(commands);
    commands.raii().bindVertexBuffers(0, *buffer->raii(), vk::DeviceSize{0});
}

void TextPass::draw_vertices(CommandBuffer &commands, GraphicsState const &state, std::size_t first,
                             std::size_t count)
{
    if (count == 0)
        return;
    set_graphics_state(commands.raii(), state);
    commands.raii().draw(static_cast<std::uint32_t>(count), 1, static_cast<std::uint32_t>(first),
                         0);
}

void TextPass::upload_and_draw(CommandBuffer &commands, FrameResources &resources,
                               std::optional<GpuBuffer> &buffer, GpuFont const &font, PushData push,
                               GraphicsState const &state)
{
    upload_vertices(commands, resources, buffer, font, push);
    draw_vertices(commands, state, 0, vertices_.size());
}

} // namespace lc1
