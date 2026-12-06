#include "lc1/vk/render/renderer.hpp"
#include "draw-validation.hpp"
#include "frame-scene.hpp"
#include "lc1/vk/render/graphics-state.hpp"
#include "lc1/vk/render/render-graph.hpp"

#include "lc1/vk/core/device.hpp"
#include "lc1/vk/resources/command-buffer.hpp"
#include "lc1/vk/resources/gpu-texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lc1 {
namespace {

vk::Format single_color_format(std::vector<vk::Format> const &formats)
{
    if (formats.size() != 1) {
        fail("renderer requires exactly one color attachment format");
    }
    return formats.front();
}

vk::SampleCountFlagBits hdr_sample_count(Device const &device, vk::Format depth_format,
                                         vk::SampleCountFlagBits requested)
{
    auto const &physical = device.raii_physical();
    auto const hdr_features =
        physical.getFormatProperties(Renderer::hdr_format).optimalTilingFeatures;
    constexpr auto required =
        vk::FormatFeatureFlagBits::eColorAttachment | vk::FormatFeatureFlagBits::eSampledImage;
    if ((hdr_features & required) != required)
        fail("RGBA16F color attachment and sampling are required for HDR rendering");
    auto const resolve = physical.getImageFormatProperties(
        Renderer::hdr_format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eTransferSrc,
        {});
    if (!(resolve.sampleCounts & vk::SampleCountFlagBits::e1))
        fail("single-sampled HDR resolve attachment is unsupported");
    auto const color = physical.getImageFormatProperties(
        Renderer::hdr_format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment,
        {});
    auto const depth = physical.getImageFormatProperties(
        depth_format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eDepthStencilAttachment, {});
    auto const supported = color.sampleCounts & depth.sampleCounts;
    for (auto const count :
         {vk::SampleCountFlagBits::e4, vk::SampleCountFlagBits::e2, vk::SampleCountFlagBits::e1})
        if (count <= requested && (supported & count))
            return count;
    fail("no supported HDR/depth sample count");
}

constexpr std::array<std::uint8_t, 4> white_pixel{255, 255, 255, 255};
constexpr std::array<std::uint8_t, 4> normal_pixel{128, 128, 255, 255};

} // namespace

Renderer::Renderer(Device const &device, std::vector<vk::Format> const &color_attachment_formats,
                   vk::SampleCountFlagBits samples)
    : device_{&device}, color_format_{single_color_format(color_attachment_formats)},
      depth_format_{find_depth_format(device)},
      main_state_{.vertex_input = VertexInput::Mesh,
                  .samples = hdr_sample_count(device, depth_format_, samples),
                  .depth_test = true},
      shaders_{device, "shaders/shader.spv"}, tone_map_shaders_{device, "shaders/tone-map.spv"},
      particle_shaders_{device, "shaders/particles.spv"},
      particle_state_{
          .samples = main_state_.samples, .depth_test = true, .depth_write = false, .blend = true},
      bloom_shaders_{device, "shaders/bloom.spv"}, text_pass_{device, main_state_.samples},
      ray_query_shadows_{device, depth_format_}, ddgi_{device}, cloud_renderer_{device},
      default_sampler_info_{Sampler::default_create_info(device)},
      white_srgb_(device, {.width = 1, .height = 1}, white_pixel, TextureColorSpace::Srgb),
      white_linear_(device, {.width = 1, .height = 1}, white_pixel, TextureColorSpace::Linear),
      flat_normal_(device, {.width = 1, .height = 1}, normal_pixel, TextureColorSpace::Linear)
{
}

void Renderer::apply_settings(GraphicsSettings const &settings)
{
    settings_ = settings;
    cloud_settings_.view_steps = settings.cloud_view_steps;
    cloud_settings_.light_steps = settings.cloud_light_steps;
    main_state_.samples = hdr_sample_count(*device_, depth_format_,
                                           static_cast<vk::SampleCountFlagBits>(settings.msaa));
    particle_state_.samples = main_state_.samples;
    text_pass_.set_samples(main_state_.samples);
    reset_history();
}

void Renderer::reset_history() noexcept
{
    ray_query_shadows_.reset_history();
    ddgi_.reset_history();
}

FrameResources Renderer::make_frame_resources(std::uint32_t object_capacity) const
{
    if (object_capacity > max_object_capacity) {
        fail("object capacity exceeds 16-bit temporal surface IDs");
    }
    auto const make_buffer = [&](vk::DeviceSize size) {
        return GpuBuffer{*device_, size,
                         vk::BufferUsageFlagBits2::eUniformBuffer |
                             vk::BufferUsageFlagBits2::eShaderDeviceAddress,
                         vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                             vma::AllocationCreateFlagBits::eMapped};
    };
    // Samplers: five material slots per draw plus the texture cache's default and
    // the text pass's clamped font sampler, DDGI and Bloom filters, and the cloud
    // layer's wrap-addressed shape sampler. Images also include HDR/shadow histories,
    // font atlas, DDGI, two Bloom images and the cloud pass's five slots.
    // Buffers: three per draw, the shared frame uniforms, the DDGI UBO
    // and the cloud parameters.
    auto heap = std::make_unique<DescriptorHeap>(
        *device_, 5ULL * object_capacity + 5,
        5ULL * object_capacity + 15 + std::tuple_size_v<decltype(FrameResources::ddgi_images)>,
        3ULL * object_capacity + 7);
    FrameResources result{RayQueryScene{*device_, object_capacity},
                          std::move(heap),
                          make_buffer(sizeof(CameraData)),
                          make_buffer(sizeof(LightsData)),
                          make_buffer(sizeof(TemporalShadowData)),
                          make_buffer(sizeof(ToneMapData)),
                          make_buffer(sizeof(CloudData))};
    result.camera_index = result.descriptor_cache->buffer(result.camera_buffer);
    result.lights_index = result.descriptor_cache->buffer(result.lights_buffer);
    result.cloud_index = result.descriptor_cache->buffer(result.cloud_buffer);
    result.pass_data.lights = result.lights_index;
    result.pass_data.temporal = result.descriptor_cache->buffer(result.temporal_buffer);
    result.pass_data.tone_map = result.descriptor_cache->buffer(result.tone_map_buffer);
    result.frame_buffers.reserve(object_capacity);
    result.object_buffers.reserve(object_capacity);
    result.material_buffers.reserve(object_capacity);
    result.material_textures.resize(object_capacity);
    for (std::uint32_t i = 0; i < object_capacity; ++i) {
        result.frame_buffers.push_back(make_buffer(sizeof(FrameResources::FrameBufferObject)));
        result.object_buffers.push_back(make_buffer(sizeof(FrameResources::ObjectBufferObject)));
        result.material_buffers.push_back(
            make_buffer(sizeof(FrameResources::MaterialBufferObject)));
        result.frame_indices.push_back(
            result.descriptor_cache->buffer(result.frame_buffers.back()));
        result.object_indices.push_back(
            result.descriptor_cache->buffer(result.object_buffers.back()));
        result.material_indices.push_back(
            result.descriptor_cache->buffer(result.material_buffers.back()));
    }
    return result;
}

void Renderer::ensure_attachments(FrameResources &resources, vk::Extent2D extent) const
{
    if (resources.attachment_samples != main_state_.samples) {
        resources.depth_image.reset();
        resources.color_image.reset();
        resources.attachment_samples = main_state_.samples;
    }
    // The caller has waited for these resources. Other submissions use their
    // own resources, so replacing these images needs no device-wide wait here.
    if (!resources.depth_image || resources.depth_image->extent() != extent) {
        vk::ImageAspectFlags depth_aspects = vk::ImageAspectFlagBits::eDepth;
        if (depth_format_ == vk::Format::eD32SfloatS8Uint ||
            depth_format_ == vk::Format::eD24UnormS8Uint) {
            // separateDepthStencilLayouts is not enabled: transition both aspects
            // of a combined format even though only depth is attached.
            depth_aspects |= vk::ImageAspectFlagBits::eStencil;
        }
        // Readers of scene.depth sample this frame slot's depth attachment.
        resources.depth_image.emplace(*device_, depth_format_, extent, 1, main_state_.samples,
                                      vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                          vk::ImageUsageFlagBits::eSampled,
                                      depth_aspects);
    }
    if (main_state_.samples != vk::SampleCountFlagBits::e1 &&
        (!resources.color_image || resources.color_image->extent() != extent)) {
        resources.color_image.emplace(*device_, hdr_format, extent, 1, main_state_.samples,
                                      vk::ImageUsageFlagBits::eColorAttachment |
                                          vk::ImageUsageFlagBits::eTransientAttachment,
                                      vk::ImageAspectFlagBits::eColor);
    }
    if (!resources.hdr_image || resources.hdr_image->extent() != extent) {
        // The caller waited this slot's fence before replacing the image.
        resources.hdr_image.emplace(*device_, hdr_format, extent, 1, vk::SampleCountFlagBits::e1,
                                    vk::ImageUsageFlagBits::eColorAttachment |
                                        vk::ImageUsageFlagBits::eSampled |
                                        vk::ImageUsageFlagBits::eTransferSrc,
                                    vk::ImageAspectFlagBits::eColor);
    }
    resources.image_index(resources.hdr_index, *resources.hdr_image);
}

void Renderer::record(CommandBuffer &cmd, FrameResources &resources, RenderTarget const &target,
                      scene::Scene const &scene, scene::FpsCamera const &camera,
                      OutputSettings output, TextFrameInput text)
{
    // Callbacks borrow this invocation's inputs and are destroyed before it returns.
    RenderGraph graph;
    add_passes(graph, resources, target, scene, camera, output, std::move(text));
    if (auto result = graph.compile(); !result)
        fail("Cannot compile render graph: {}", result.error());
    graph.execute(cmd);
}

void Renderer::add_passes(RenderGraph &graph, FrameResources &resources, RenderTarget const &target,
                          scene::Scene const &input, scene::FpsCamera const &camera,
                          OutputSettings output, TextFrameInput text)
{
    vk::Extent2D const extent{
        std::max(1U, static_cast<std::uint32_t>(target.extent.width * settings_.render_scale)),
        std::max(1U, static_cast<std::uint32_t>(target.extent.height * settings_.render_scale))};
    if (!settings_.bloom)
        output.bloom_strength = 0;
    auto lights = input.lights();
    for (auto &light : lights)
        light.shadow_sample_count = std::min(light.shadow_sample_count, settings_.shadow_samples);
    bool const ray_queries =
        settings_.shadows || (settings_.ddgi && input.diffuse_gi().has_value());
    auto draws = input.draws(camera.view_projection_matrix());
    validate_draws(resources, target.extent, draws);
    resources.skinned_geometry.resize(draws.size());
    for (std::size_t i = 0; i < draws.size(); ++i) {
        auto &draw = draws[i];
        if (!draw.skinned_vertices)
            continue;
        auto &geometry = resources.skinned_geometry[i];
        if (geometry.source != draw.mesh) {
            geometry.mesh = std::make_unique<GpuMesh>(*device_, draw.skinned_vertices->size(),
                                                      draw.skin_indices);
            geometry.source = draw.mesh;
        }
        draw.source_mesh = draw.mesh;
        draw.mesh = geometry.mesh.get();
    }
    if (lights.size() > max_num_lights)
        fail("light count exceeds supported capacity {}", max_num_lights);

    if (!std::isfinite(output.exposure) || output.exposure <= 0.0F)
        fail("exposure must be finite and positive");
    if (!std::isfinite(output.bloom_strength) || output.bloom_strength < 0)
        fail("bloom strength must be finite and nonnegative");
    if (output.encoding == OutputEncoding::Srgb && color_format_ != vk::Format::eR8G8B8A8Unorm &&
        color_format_ != vk::Format::eB8G8R8A8Unorm)
        fail("manual sRGB output requires an RGBA8/BGRA8 UNORM target");

    graph.import_resource("frame.inputs");
    graph.import_resource("output.target");
    auto const scene = std::make_shared<FrameScene const>(FrameScene{
        .camera = camera,
        .lights = std::move(lights),
        .draws = std::move(draws),
        .diffuse_gi = settings_.ddgi ? input.diffuse_gi() : std::nullopt,
        .sky_color = input.sky() ? input.sky()->color : scene::Sky{}.color,
        .fog = input.fog(),
        .particles =
            std::vector<scene::Particle>{input.particles().begin(), input.particles().end()},
        .graphics = settings_,
    });
    graph.add_pass("Frame uniforms", {"frame.inputs"}, {"frame.uniforms"},
                   [&resources, scene](CommandBuffer &) { resources.upload_uniforms(*scene); });
    graph.add_pass("Skinned geometry", {"frame.inputs"}, {"geometry.ready"},
                   [this, &resources, scene, ray_queries](CommandBuffer &cmd) {
                       std::vector<MeshDeformation> updates;
                       for (std::size_t i = 0; i < scene->draws.size(); ++i)
                           if (auto const &vertices = scene->draws[i].skinned_vertices)
                               updates.push_back({resources.skinned_geometry[i].mesh.get(),
                                                  *vertices, scene->draws[i].skinned_bounds,
                                                  scene->draws[i].skinned_has_tangents});
                       GpuMesh::update_vertices(*device_, cmd.raii(), updates, ray_queries);
                   });
    if (ray_queries)
        graph.add_pass("Ray-query scene", {"frame.inputs", "geometry.ready"}, {"ray.scene"},
                       [&resources, scene](CommandBuffer &cmd) {
                           resources.ray_scene.update(cmd.raii(), scene->draws);
                       });
    ray_query_shadows_.add_passes(graph, resources, extent, scene);
    graph.add_pass(
        "Material preparation", {"frame.inputs"}, {"material.frame"},
        [this, &resources, scene](CommandBuffer &) { prepare_materials(resources, scene->draws); });
    ddgi_.add_passes(graph, resources, extent, scene);
    bool const clouds_enabled = cloud_settings_.enabled && settings_.clouds;
    std::vector<std::string> hdr_inputs{"frame.inputs", "frame.uniforms", "geometry.ready",
                                        "material.frame"};
    if (settings_.shadows)
        hdr_inputs.emplace_back(settings_.shadow_filter ? "shadow.filtered_visibility"
                                                        : "shadow.temporal_visibility");
    if (scene->diffuse_gi) {
        hdr_inputs.emplace_back("scene.surface");
        hdr_inputs.emplace_back("ddgi.irradiance");
    }
    graph.add_attachment_pass(
        "HDR lighting", std::move(hdr_inputs),
        {{"hdr.color", resources.hdr_image}, {"scene.depth", resources.depth_image}},
        [this, &resources, extent, scene, text,
         output](CommandBuffer &commands, std::span<vk::AttachmentStoreOp const> stores) {
            record_hdr(commands, resources, extent, *scene, text, stores[0], stores[1],
                       output.transparent_background);
        });
    // Clouds stand between the lit scene and the output chain: Bloom and tone mapping
    // both read the composited HDR image, so the layer's radiance is bloomed and tone
    // mapped with everything else instead of being pasted on afterwards.
    if (clouds_enabled) {
        cloud_renderer_.add_passes(graph, resources, extent, cloud_settings_, scene);
    }
    auto const [hdr_name, hdr_slot] = clouds_enabled
                                          ? std::pair{"hdr.cloud", &resources.hdr_cloud_index}
                                          : std::pair{"hdr.color", &resources.hdr_index};
    std::vector<std::string> tone_map_inputs{hdr_name};
    if (output.bloom_strength > 0) {
        graph.add_pass("Bloom", {hdr_name}, {"bloom.color"},
                       [this, &resources, extent, hdr_slot](CommandBuffer &commands) {
                           record_bloom(commands, resources, extent, hdr_slot->value());
                       });
        tone_map_inputs.emplace_back("bloom.color");
    }
    graph.add_in_place_pass("Tone mapping", std::move(tone_map_inputs), "output.target",
                            "output.color",
                            [this, &resources, target, output, hdr_slot](CommandBuffer &commands) {
                                tone_map(commands, resources, target, output, hdr_slot->value());
                            });
    // Always registered, even with nothing to draw: the overlay passes consume its
    // output name, and a conditionally absent producer would not compile.
    graph.add_in_place_pass("UI text", {"output.color"}, "output.color", "output.ui_text",
                            [this, &resources, target, text](CommandBuffer &commands) {
                                record_screen_text(commands, resources, target, text);
                            });
}

void Renderer::prepare_materials(FrameResources &resources, std::span<DrawItem const> draws)
{
    auto &heap = *resources.descriptor_heap;
    // Reuse descriptors within this recording; resource bindings may change next frame.
    std::unordered_map<GpuTexture const *, HeapIndex> frame_images;
    std::unordered_map<Sampler const *, HeapIndex> frame_samplers;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        auto const &info = *draws[i].material;
        auto const &p = info.parameters;
        std::array const textures{info.base_color, info.metallic_roughness, info.normal,
                                  info.occlusion, info.emissive};
        std::array const fallbacks{&white_srgb_, &white_linear_, &flat_normal_, &white_linear_,
                                   &white_srgb_};
        std::array<HeapIndex, 5> images;
        std::array<HeapIndex, 5> samplers;
        for (std::size_t slot = 0; slot < textures.size(); ++slot) {
            auto const &texture =
                textures[slot].texture ? *textures[slot].texture : *fallbacks[slot];
            auto &indices = resources.material_textures[i][slot];
            auto const [image, new_image] = frame_images.try_emplace(&texture);
            if (new_image) {
                if (indices.image)
                    heap.write_image(*indices.image, texture.image());
                else
                    indices.image = heap.allocate_image(texture.image());
                image->second = *indices.image;
            }
            auto const [sampler, new_sampler] = frame_samplers.try_emplace(textures[slot].sampler);
            if (new_sampler) {
                auto const &sampler_info = textures[slot].sampler
                                               ? textures[slot].sampler->create_info()
                                               : default_sampler_info_;
                if (indices.sampler)
                    heap.write_sampler(*indices.sampler, sampler_info);
                else
                    indices.sampler = heap.allocate_sampler(sampler_info);
                sampler->second = *indices.sampler;
            }
            images[slot] = image->second;
            samplers[slot] = sampler->second;
        }
        FrameResources::MaterialBufferObject const material_bo{
            .base_color_factor = p.base_color_factor,
            .metallic_factor = p.metallic_factor,
            .roughtness_factor = p.roughness_factor,
            .base_color_texture_index = images[0],
            .base_color_texture_sampler_index = samplers[0],
            .metallic_roughness_texture_index = images[1],
            .metallic_roughness_texture_sampler_index = samplers[1],
            .normal_scale = p.normal_scale,
            .normal_texture_index = images[2],
            .normal_texture_sampler_index = samplers[2],
            .occlusion_strength = p.occlusion_strength,
            .occlusion_texture_index = images[3],
            .occlusion_texture_sampler_index = samplers[3],
            .emissive_factor = p.emissive_factor,
            .emissive_texture_index = images[4],
            .emissive_texture_sampler_index = samplers[4],
            .flags = info.normal.texture ? 1U : 0U,
        };
        resources.material_buffers[i].upload(std::as_bytes(std::span{&material_bo, 1}));
    }
}

void Renderer::record_hdr(CommandBuffer &cmd, FrameResources &resources, vk::Extent2D extent,
                          FrameScene const &scene, TextFrameInput const &text,
                          vk::AttachmentStoreOp color_store, vk::AttachmentStoreOp depth_store,
                          bool transparent_background)
{
    auto &command_buffer = cmd.raii();
    ensure_attachments(resources, extent);
    cmd.bind_descriptor_heap(*resources.descriptor_heap);

    GpuImage const &depth_image = *resources.depth_image;

    constexpr auto depth_stages = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                  vk::PipelineStageFlagBits2::eLateFragmentTests;
    // Depth is cleared every frame, so discard its old contents. Keep the
    // dependency on earlier depth writes when reusing an existing image.
    depth_image.transition_layout(command_buffer, vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eDepthStencilAttachmentOptimal, depth_stages,
                                  vk::AccessFlagBits2::eDepthStencilAttachmentWrite, depth_stages,
                                  vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite);

    vk::RenderingInfo rendering{
        .renderArea =
            {
                .offset = vk::Offset2D{.x = 0, .y = 0},
                .extent = extent,
            },
        // must not be 0: VUID-VkRenderingInfo-viewMask-06069
        .layerCount = 1,
    };
    // The scene's sky is the background every uncovered pixel keeps.
    vk::ClearColorValue const clear_color{
        std::array<float, 4>{scene.sky_color.x, scene.sky_color.y, scene.sky_color.z,
                             transparent_background ? 0.0F : 1.0F}};

    // Preserve the dependency on prior shader reads when this frame slot is reused.
    resources.hdr_image->transition_layout(
        command_buffer, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader |
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::RenderingAttachmentInfo color_attachment{
        .imageView = *resources.hdr_image->view(),
        // The HDR barrier above establishes this layout before rendering.
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = color_store,
        .clearValue = vk::ClearValue{}.setColor(clear_color),
    };
    if (resources.color_image) {
        resources.color_image->transition_layout(
            command_buffer, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
        color_attachment.imageView = *resources.color_image->view();
        if (color_store == vk::AttachmentStoreOp::eStore) {
            color_attachment.resolveMode = vk::ResolveModeFlagBits::eAverage;
            color_attachment.resolveImageView = *resources.hdr_image->view();
            color_attachment.resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal;
        }
        // Only the single-sampled output must survive the rendering pass.
        color_attachment.storeOp = vk::AttachmentStoreOp::eDontCare;
    }
    rendering.setColorAttachments(color_attachment);

    vk::RenderingAttachmentInfo const depth_attachment{
        .imageView = *depth_image.view(),
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = depth_store,
        .clearValue = vk::ClearValue{}.setDepthStencil({.depth = 1.0F, .stencil = 0}),
    };
    rendering.setPDepthAttachment(&depth_attachment);

    command_buffer.beginRendering(rendering);

    shaders_.bind_to_command_buffer(cmd);
    set_graphics_state(command_buffer, main_state_);
    // Render area, viewport and scissor use the same caller-provided extent.
    // Negative height flips Y for glm, whose clip-space Y points up where
    // Vulkan's points down. y moves to the bottom edge to match: with y = 0,
    // the flipped viewport would cover [-height, 0], entirely off-screen.
    command_buffer.setViewportWithCount(vk::Viewport{
        .x = 0.0F,
        .y = static_cast<float>(extent.height),
        .width = static_cast<float>(extent.width),
        .height = -static_cast<float>(extent.height),
        .minDepth = 0.0F,
        .maxDepth = 1.0F,
    });
    command_buffer.setScissorWithCount(vk::Rect2D{.offset = {.x = 0, .y = 0}, .extent = extent});

    for (std::size_t i = 0; i < scene.draws.size(); ++i) {
        if (scene.draws[i].outside_view || scene.draws[i].view_index_count == 0)
            continue;
        FrameResources::FrameBufferObject const frame_bo{
            .clear_color = {},
            .camera_index = resources.camera_index,
            .lights_index = resources.lights_index,
            .object_data_index = resources.object_indices[i],
            .material_index = resources.material_indices[i],
            .shadow_visibility_index =
                scene.graphics.shadows
                    ? (scene.graphics.shadow_filter ? *resources.shadow_visibility_index
                                                    : *resources.resolved_visibility_index)
                    : 0xffffffffU,
            .diffuse_gi_index = scene.diffuse_gi ? *resources.ddgi_index : 0xffffffffU,
        };
        resources.frame_buffers[i].upload(std::as_bytes(std::span{&frame_bo, 1}));
        FrameResources::PushData const push_data{.frame_buffer_index = resources.frame_indices[i]};
        cmd.push_data(std::span{&push_data, 1});

        DrawItem const &item = scene.draws[i];
        // Roads are separate decal draws. Negative constant/slope bias wins the depth
        // test against the terrain at distance, where a centimetre of geometric lift is
        // below the available depth resolution.
        command_buffer.setDepthBiasEnable(item.depth_bias ? vk::True : vk::False);
        if (item.depth_bias)
            command_buffer.setDepthBias(-1.25F, 0.0F, -1.75F);
        else
            command_buffer.setDepthBias(0.0F, 0.0F, 0.0F);
        // A reflected model reverses winding; callers never need to flip cull mode.
        command_buffer.setFrontFace(glm::determinant(glm::mat3{item.model_matrix}) < 0.0F
                                        ? vk::FrontFace::eClockwise
                                        : vk::FrontFace::eCounterClockwise);
        item.mesh->draw(command_buffer, item.view_index_count);
    }

    // World text shares this scope's colour and depth
    // attachments, so it is occluded like any other scene geometry, needs no
    // second resolve, and the transient MSAA attachment keeps loadOp Clear.
    if (text.font != nullptr && !text.world.empty())
        text_pass_.draw_world(cmd, resources, *text.font, text.world,
                              scene.camera.view_projection_matrix());

    record_particles(cmd, resources, scene.camera, scene.particles, scene.fog);
    command_buffer.endRendering();
}

void Renderer::record_screen_text(CommandBuffer &cmd, FrameResources &resources,
                                  RenderTarget const &target, TextFrameInput const &text)
{
    if (text.font == nullptr || text.screen.empty())
        return;
    auto &command_buffer = cmd.raii();
    // Make tone mapping's writes visible to this attachment load and blending, as
    // the ImGui overlay does for its own draws.
    vk::MemoryBarrier2 const barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
    };
    command_buffer.pipelineBarrier2(vk::DependencyInfo{}.setMemoryBarriers(barrier));
    vk::RenderingAttachmentInfo const color{
        .imageView = **target.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    vk::RenderingInfo rendering{
        .renderArea = {.offset = {.x = 0, .y = 0}, .extent = target.extent},
        .layerCount = 1,
    };
    rendering.setColorAttachments(color);
    command_buffer.beginRendering(rendering);
    command_buffer.setViewportWithCount(vk::Viewport{
        .x = 0.0F,
        .y = 0.0F,
        .width = static_cast<float>(target.extent.width),
        .height = static_cast<float>(target.extent.height),
        .minDepth = 0.0F,
        .maxDepth = 1.0F,
    });
    command_buffer.setScissorWithCount(
        vk::Rect2D{.offset = {.x = 0, .y = 0}, .extent = target.extent});
    text_pass_.draw_screen(cmd, resources, target.extent, *text.font, text.screen);
    command_buffer.endRendering();
}

} // namespace lc1

namespace lc1 {

vk::SampleCountFlagBits Renderer::sample_count() const
{
    return main_state_.samples;
}

CloudSettings &Renderer::cloud_settings()
{
    return cloud_settings_;
}

CloudSettings const &Renderer::cloud_settings() const
{
    return cloud_settings_;
}

} // namespace lc1
