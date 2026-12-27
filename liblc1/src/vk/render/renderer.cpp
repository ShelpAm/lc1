#include "lc1/vk/render/renderer.hpp"
#include "draw-validation.hpp"
#include "frame-scene.hpp"
#include "lc1/vk/render/descriptor-heap-capacity.hpp"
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
        throw Error("renderer requires exactly one color attachment format");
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
        throw Error("RGBA16F color attachment and sampling are required for HDR rendering");
    auto const resolve = physical.getImageFormatProperties(
        Renderer::hdr_format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eTransferSrc,
        {});
    if (!(resolve.sampleCounts & vk::SampleCountFlagBits::e1))
        throw Error("single-sampled HDR resolve attachment is unsupported");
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
    throw Error("no supported HDR/depth sample count");
}

constexpr std::array<std::uint8_t, 4> white_pixel{255, 255, 255, 255};
constexpr std::array<std::uint8_t, 4> normal_pixel{128, 128, 255, 255};
constexpr float water_ray_length = 1024.F;

} // namespace

Renderer::Renderer(Device const &device, std::vector<vk::Format> const &color_attachment_formats,
                   vk::SampleCountFlagBits samples)
    : device_{&device}, color_format_{single_color_format(color_attachment_formats)},
      depth_format_{find_depth_format(device)},
      main_state_{.vertex_input = VertexInput::Mesh,
                  .samples = hdr_sample_count(device, depth_format_, samples),
                  .depth_test = true},
      skin_shader_{ShaderObject::load_from_file(device, "shaders/skinning.spv", "skinMain",
                                                vk::ShaderStageFlagBits::eCompute, {})},
      cluster_shader_{ShaderObject::load_from_file(device, "shaders/clusters.spv", "clusterMain",
                                                   vk::ShaderStageFlagBits::eCompute, {})},
      shaders_{device, "shaders/shader.spv"}, dry_shaders_{device, "shaders/opaque-dry.spv"},
      pixel_shaders_{device, "shaders/opaque-pixel.spv"},
      dry_pixel_shaders_{device, "shaders/opaque-dry-pixel.spv"},
      water_shaders_{device, "shaders/water.spv"},
      tone_map_shaders_{device, "shaders/tone-map.spv"},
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
    fire_.reset_history();
}

FrameResources Renderer::make_frame_resources(std::uint32_t object_capacity) const
{
    if (object_capacity > max_object_capacity) {
        throw Error("object capacity exceeds 16-bit temporal surface IDs");
    }
    auto const make_buffer = [&](vk::DeviceSize size) {
        return GpuBuffer{*device_, size,
                         vk::BufferUsageFlagBits2::eUniformBuffer |
                             vk::BufferUsageFlagBits2::eShaderDeviceAddress,
                         vma::AllocationCreateFlagBits::eHostAccessSequentialWrite |
                             vma::AllocationCreateFlagBits::eMapped};
    };
    auto const heap_properties =
        device_->raii_physical()
            .getProperties2<vk::PhysicalDeviceProperties2,
                            vk::PhysicalDeviceDescriptorHeapPropertiesEXT>()
            .get<vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
    // Material draws share samplers by configuration; the default cache, font,
    // DDGI, Bloom and clouds also need samplers. Images include five material slots
    // per draw, HDR/shadow histories, shadow storage, font atlas, DDGI, two Bloom images and the
    // cloud pass's five slots. Buffers include three per draw, shared frame
    // uniforms, the DDGI UBO and cloud parameters.
    auto const capacities = frame_descriptor_heap_capacities(
        heap_properties,
        5ULL * object_capacity + 16 + std::tuple_size_v<decltype(FrameResources::ddgi_images)>,
        3ULL * object_capacity + 7);
    auto heap = std::make_unique<DescriptorHeap>(*device_, capacities.samplers, capacities.images,
                                                 capacities.buffers, 0);
    FrameResources result{*device_,
                          object_capacity,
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
    result.material_textures.resize(object_capacity);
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
        throw Error("Cannot compile render graph: {}", result.error());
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
    bool const gi = settings_.ddgi && input.diffuse_gi().has_value();
    auto const view = camera.view_matrix();
    auto const vp = camera.projection_matrix() * view;
    auto const water_bounds = input.visible_water_bounds(view, vp);
    bool const water = water_bounds.has_value();
    bool const lighting_rays = settings_.shadows || gi;
    bool const ray_queries = lighting_rays || water;
    auto draws = input.draws(vp, ray_queries, scene::Scene::Skinning::Compute);
    validate_draws(resources, target.extent, draws);
    bool compute_skinning = lighting_rays;
    if (water && !lighting_rays) {
        // Reflections can hit off-screen meshes, but a distant lake cannot see the
        // entire foreground. Each extra interface advances at most 9.6 m plus bias.
        float const reach = water_ray_length + 10.F * (settings_.water_bounces - 1);
        auto const low = (*water_bounds)[0] - reach;
        auto const high = (*water_bounds)[1] + reach;
        for (auto &draw : draws) {
            if (!draw.casts_shadow)
                continue;
            auto const &bounds = draw.skin_palette ? draw.skinned_bounds : draw.mesh->bounds();
            auto const [lo, hi] = scene::transformed_bounds(view * draw.model_matrix, bounds);
            if (glm::any(glm::lessThan(hi, low)) || glm::any(glm::greaterThan(lo, high)))
                draw.casts_shadow = false;
            else if (draw.skin_palette)
                compute_skinning = true;
        }
    }
    resources.ray_scene.begin_frame(ray_queries);
    if (!water && !gi)
        resources.ray_geometry.reset();
    // Streaming can shift every draw index at once. Keep matches in place and
    // redistribute displaced allocations by skin binding within this idle frame slot.
    std::unordered_map<GpuBuffer const *, std::vector<FrameResources::SkinnedGeometry>> displaced;
    auto &slots = resources.skinned_geometry;
    if (!compute_skinning)
        slots.clear();
    for (std::size_t i = 0; i < slots.size(); ++i) {
        auto &slot = slots[i];
        if (!slot.mesh || (i < draws.size() && slot.source == draws[i].skin_input))
            continue;
        displaced[slot.source].push_back(std::move(slot));
        slot.source = nullptr;
    }
    if (compute_skinning)
        slots.resize(draws.size());
    // Scene shares immutable palettes only within the same skin binding.
    std::unordered_map<std::vector<glm::mat4x3> const *, std::size_t> poses;
    std::size_t transform_bytes = 0;
    std::vector<MeshDeformation> updates;
    for (std::size_t i = 0; i < draws.size(); ++i) {
        auto &draw = draws[i];
        if (!draw.skin_palette ||
            (!compute_skinning && (draw.outside_view || draw.view_index_count == 0)))
            continue;
        auto const [pose, inserted] = poses.try_emplace(draw.skin_palette.get(), i);
        if (!inserted) {
            auto const &first = draws[pose->second];
            draw.skin_offset = first.skin_offset;
            draw.source_mesh = first.source_mesh;
            draw.mesh = first.mesh;
            continue;
        }
        MeshDeformation update{nullptr,
                               draw.mesh,
                               draw.skin_input,
                               *draw.skin_palette,
                               draw.skinned_bounds,
                               draw.skinned_has_tangents};
        if (!compute_skinning) {
            updates.push_back(update);
            draw.skin_offset = transform_bytes;
            transform_bytes += update.palette.size_bytes();
            continue;
        }
        draw.source_mesh = draw.mesh;
        auto &geometry = slots[i];
        if (!geometry.mesh) {
            auto found = displaced.find(draw.skin_input);
            if (found != displaced.end() && !found->second.empty()) {
                geometry = std::move(found->second.back());
                found->second.pop_back();
            }
            else
                geometry.mesh = std::make_unique<GpuMesh>(*device_, draw.mesh->vertex_count(),
                                                          *draw.skin_indices);
            geometry.source = draw.skin_input;
        }
        draw.mesh = geometry.mesh.get();
        // The palette is immutable. World transforms affect the TLAS, not local vertices.
        if (geometry.palette == draw.skin_palette)
            continue;
        geometry.palette = draw.skin_palette;
        update.mesh = geometry.mesh.get();
        updates.push_back(update);
    }
    // Keep directional lights first, then nearby emitters. Only the prefix owns visibility.
    if (lights.size() > max_shadow_lights) {
        auto priority = [&](scene::Light const &light) {
            auto const offset = light.position - camera.position();
            return light.type == 0 ? -1.F : glm::dot(offset, offset);
        };
        auto const limit = lights.size() > max_num_lights ? max_num_lights : max_shadow_lights;
        std::ranges::partial_sort(lights, lights.begin() + limit, {}, priority);
        if (lights.size() > max_num_lights)
            lights.resize(max_num_lights);
    }

    if (!std::isfinite(output.exposure) || output.exposure <= 0.0F)
        throw Error("exposure must be finite and positive");
    if (!std::isfinite(output.bloom_strength) || output.bloom_strength < 0)
        throw Error("bloom strength must be finite and nonnegative");
    if (output.encoding == OutputEncoding::Srgb && color_format_ != vk::Format::eR8G8B8A8Unorm &&
        color_format_ != vk::Format::eB8G8R8A8Unorm)
        throw Error("manual sRGB output requires an RGBA8/BGRA8 UNORM target");

    graph.import_resource("frame.inputs");
    graph.import_resource("output.target");
    auto const scene = std::make_shared<FrameScene const>(FrameScene{
        .camera = camera,
        .lights = std::move(lights),
        .draws = std::move(draws),
        .deformations = std::move(updates),
        .diffuse_gi = settings_.ddgi ? input.diffuse_gi() : std::nullopt,
        .sky_radiance = input.diffuse_gi() ? input.diffuse_gi()->sky_radiance : glm::vec3{0},
        .sky_color = input.sky() ? input.sky()->color : scene::Sky{}.color,
        .sky_seconds = input.sky() ? input.sky()->elapsed_seconds : 0.F,
        .fog = input.fog(),
        .particles =
            std::vector<scene::Particle>{input.particles().begin(), input.particles().end()},
        .graphics = settings_,
        .water_field = input.water_field(),
    });
    graph.add_pass("Frame uniforms", {"frame.inputs"}, {"frame.uniforms"},
                   [this, &resources, scene](CommandBuffer &) {
                       resources.upload_uniforms(*device_, *scene);
                   });
    if (scene->lights.size() > cluster_threshold)
        graph.add_pass("Light clusters", {"frame.uniforms"}, {"light.clusters"},
                       [this, &resources, scene](CommandBuffer &cmd) {
                           cmd.bind_descriptor_heap(*resources.descriptor_heap);
                           cmd.bind_shaders(std::array{vk::ShaderStageFlagBits::eCompute},
                                            std::array{*cluster_shader_.raii()});
                           std::array const indices{resources.camera_index, resources.lights_index};
                           cmd.push_data(std::span{indices.data(), indices.size()});
                           cmd.raii().dispatch(cluster_columns / 8, (cluster_rows + 7) / 8,
                                               cluster_slices * ((scene->lights.size() + 31) / 32));
                           vk::MemoryBarrier2 const ready{
                               .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                               .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                               .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                                               vk::PipelineStageFlagBits2::eComputeShader,
                               .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead};
                           cmd.raii().pipelineBarrier2(
                               vk::DependencyInfo{}.setMemoryBarriers(ready));
                       });
    graph.add_pass("Skinned geometry", {"frame.inputs"}, {"geometry.ready"},
                   [this, &resources, scene, compute_skinning](CommandBuffer &cmd) {
                       skin_geometry(cmd, resources, *scene, compute_skinning);
                   });
    graph.add_pass(
        "Material preparation", {"frame.inputs"}, {"material.frame"},
        [this, &resources, scene](CommandBuffer &) { prepare_materials(resources, scene->draws); });
    if (ray_queries)
        graph.add_pass("Ray-query scene", {"frame.inputs", "geometry.ready", "material.frame"},
                       {"ray.scene"}, [this, &resources, scene, water](CommandBuffer &cmd) {
                           resources.ray_scene.update(cmd.raii(), scene->draws);
                           if (water || scene->diffuse_gi)
                               resources.upload_ray_geometry(*device_, *scene);
                       });
    ray_query_shadows_.add_passes(graph, resources, extent, scene);
    ddgi_.add_passes(graph, resources, extent, scene);
    bool const clouds_enabled = cloud_settings_.enabled && settings_.clouds;
    std::vector<std::string> hdr_inputs{"frame.inputs", "frame.uniforms", "geometry.ready",
                                        "material.frame"};
    if (scene->lights.size() > cluster_threshold)
        hdr_inputs.emplace_back("light.clusters");
    if (water || (settings_.shadows && settings_.water_steps > 0 && scene->water_field))
        hdr_inputs.emplace_back("ray.scene");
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
    // The sky replaces uncovered background pixels, so depth-tested flames must
    // blend into its result, even when there is no opaque geometry behind them.
    RenderGraph::SampledAttachment const background{clouds_enabled ? "hdr.cloud" : "hdr.color",
                                                    clouds_enabled ? resources.hdr_cloud_image
                                                                   : resources.hdr_image};
    auto const *hdr_slot = clouds_enabled ? &resources.hdr_cloud_index : &resources.hdr_index;
    bool const fire =
        fire_.add_passes(graph, *device_, resources, extent, background, camera, input);
    auto const hdr_name = fire ? "hdr.fire" : background.name;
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
    std::unordered_map<GpuTexture const *, HeapIndex> frame_images;
    std::unordered_map<MaterialInfo const *, std::size_t> records;
    auto &sampler_configs = resources.material_sampler_configs;
    auto &sampler_slots = resources.material_sampler_slots;
    sampler_configs.clear();
    for (std::size_t i = 0; i < draws.size(); ++i) {
        // Rebuild the mapping every frame so edits to a shared material are visible.
        auto const &info = *draws[i].material;
        auto const [record, inserted] = records.try_emplace(&info, records.size());
        auto const index = record->second;
        resources.material_indices[i] = resources.materials.indices[index];
        if (!inserted)
            continue;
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
            auto &indices = resources.material_textures[index][slot];
            auto const [image, new_image] = frame_images.try_emplace(&texture);
            if (new_image) {
                if (indices.image)
                    heap.write_image(*indices.image, texture.image(),
                                     vk::ImageLayout::eShaderReadOnlyOptimal);
                else
                    indices.image = heap.allocate_image(texture.image(),
                                                        vk::ImageLayout::eShaderReadOnlyOptimal);
                image->second = *indices.image;
            }
            auto const &sampler_info = textures[slot].sampler
                                           ? textures[slot].sampler->create_info()
                                           : default_sampler_info_;
            auto const found = std::ranges::find(sampler_configs, sampler_info);
            auto const sampler = static_cast<std::size_t>(found - sampler_configs.begin());
            if (found == sampler_configs.end()) {
                if (sampler == sampler_slots.size())
                    sampler_slots.push_back(heap.allocate_sampler(sampler_info));
                else
                    heap.write_sampler(sampler_slots[sampler], sampler_info);
                sampler_configs.push_back(sampler_info);
            }
            images[slot] = image->second;
            samplers[slot] = sampler_slots[sampler];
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
            // The fallback white MR texture carries no earth masks.
            .flags = (info.normal.texture ? 1U : 0U) | (info.metallic_roughness.texture ? 2U : 0U),
            .triplanar_scale = info.triplanar_scale,
        };
        resources.materials.write(index, material_bo);
    }
    resources.materials.flush(records.size());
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
    if (depth_store == vk::AttachmentStoreOp::eStore)
        resources.image_index(resources.depth_index, depth_image);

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

    // The water field also contains damp banks outside the visible water mesh.
    bool const dry =
        !scene.water_field && !(scene.diffuse_gi && scene.diffuse_gi->emissive_lighting);
    if (scene.graphics.sample_shading)
        (dry ? dry_shaders_ : shaders_).bind_to_command_buffer(cmd);
    else
        (dry ? dry_pixel_shaders_ : pixel_shaders_).bind_to_command_buffer(cmd);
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

    // A submerged view of the bed never intersects the water draw. Resolve
    // the camera's containing layer once, including caves below another pool.
    float camera_water_depth = 0;
    if (scene.water_field && !scene.water_field->cells.empty()) {
        auto const eye = scene.camera.position();
        int const x = int(std::round(eye.x * 4)), z = int(std::round(eye.z * 4));
        auto const &cells = scene.water_field->cells;
        auto const mask = cells.size() - 1;
        auto slot = ((unsigned(x) * 73856093U) ^ (unsigned(z) * 19349663U)) & mask;
        while (cells[slot].position.w > 0) {
            auto const &sample = cells[slot];
            if (sample.position.x == x && sample.position.y == z && sample.motion.z > 0 &&
                eye.y >= sample.motion.w && eye.y < sample.position.z) {
                camera_water_depth = sample.motion.z;
                break;
            }
            slot = (slot + 1) & mask;
        }
    }
    // All pages of the water field share one animation clock.
    float wave_time = 0;
    if (camera_water_depth > 0 && scene.graphics.water_caustics > 0)
        for (auto const &item : scene.draws)
            if (item.water.grid) {
                wave_time = item.water.time;
                break;
            }
    // Keep draw IDs intact for the descriptor heap and visibility pass.
    // Composite water only after the opaque riverbed and submerged actors.
    for (bool water : {false, true}) {
        if (water) {
            // The optical shader supplies both sides of the interface.
            // Keep depth writes so the nearest sheet wins across stacked pools.
            water_shaders_.bind_to_command_buffer(cmd);
            command_buffer.setCullMode(vk::CullModeFlagBits::eNone);
        }
        for (std::size_t i = 0; i < scene.draws.size(); ++i) {
            auto const &item = scene.draws[i];
            if (item.outside_view || item.view_index_count == 0 || bool(item.water.grid) != water)
                continue;
            FrameResources::FrameBufferObject const frame_bo{
                .sky_radiance = {scene.sky_radiance, 0},
                .sky_color = {scene.sky_color, 0},
                .camera_index = resources.camera_index,
                .lights_index = resources.lights_index,
                .object_data_index = resources.objects.indices[i],
                .material_index = resources.material_indices[i],
                .shadow_visibility_index =
                    scene.graphics.shadows
                        ? (scene.graphics.shadow_filter ? *resources.shadow_visibility_index
                                                        : *resources.resolved_visibility_index)
                        : 0xffffffffU,
                .diffuse_gi_index = scene.diffuse_gi ? *resources.ddgi_index : 0xffffffffU,
                .scene = water || (camera_water_depth > 0 && scene.graphics.shadows &&
                                   scene.graphics.water_steps > 0)
                             ? resources.ray_scene.address()
                             : 0,
                .geometry = water ? resources.ray_geometry->device_address() : 0,
                .water_field = scene.water_field ? resources.field_buffer->device_address() : 0,
                .water_optics = {scene.graphics.water_absorption, scene.graphics.water_scattering,
                                 scene.graphics.water_waves, scene.graphics.water_foam},
                .water_detail = {scene.graphics.water_caustics, camera_water_depth, wave_time,
                                 water_ray_length},
                .water_budget = {scene.graphics.water_bounces, scene.graphics.water_steps,
                                 scene.water_field
                                     ? static_cast<unsigned>(scene.water_field->cells.size() - 1)
                                     : 0U,
                                 scene.graphics.wet_banks ? 1U : 0U},
            };
            resources.frames.write(i, frame_bo);
            FrameResources::PushData push_data{.frame_buffer_index = resources.frames.indices[i]};
            if (item.skin_input && !item.source_mesh) {
                push_data.skin_influences = item.skin_input->device_address();
                push_data.skin_palette =
                    resources.skin_parameters->device_address() + item.skin_offset;
            }
            cmd.push_data(std::span{&push_data, 1});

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
    }

    resources.frames.flush(scene.draws.size());

    // World text shares this scope's colour and depth
    // attachments, so it is occluded like any other scene geometry, needs no
    // second resolve, and the transient MSAA attachment keeps loadOp Clear.
    if (text.font != nullptr && !text.world.empty())
        text_pass_.draw_world(cmd, resources, *text.font, text.world);

    record_particles(cmd, resources, scene.camera, scene.particles, scene.fog,
                     scene.graphics.water_mist);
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
