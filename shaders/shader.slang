import ray_shadows;
import mesh_vertex;
import modules.water_field;
import modules.water_detail;
import modules.triplanar;
import frame_uniforms;
import lights;
import shadow_values;
import modules.pbr;
#include "generated/modules/material.slang"
import modules.normal;
import ddgi_screen;

#ifdef LC1_DRY_OPAQUE
static const bool dry_opaque = true;
#else
static const bool dry_opaque = false;
#endif

struct PushData {
    uint frame_buffer_index;
    uint padding;
    VertexInfluences *skin_influences;
    float *skin_palette;
};

[[vk::push_constant]]
PushData push_data;

struct FrameBufferObject {
    float4 sky_radiance;
    float4 sky_color;

    uint camera_index; // view projection
    uint lights_index;
    uint object_data_index; // model
    uint material_index;
    uint shadow_visibility_index;
    uint diffuse_gi_index;
    uint64_t scene;
    uint64_t geometry;
    WaterSample *water_field;
    float4 water_optics; // absorption, scattering, wave strength, foam
    float4 water_detail; // caustic strength, water column depth at camera, wave time, ray length
    uint4 water_budget; // interfaces, volume samples, table mask, wet banks
};

#include "modules/water_volume.slang"
#ifdef LC1_WATER
#include "modules/water_path.slang"
#endif

// At a silhouette the pixel center can lie outside the covered triangle.
#ifdef LC1_PIXEL_SHADING
#define LC1_INTERPOLATION centroid
#else
#define LC1_INTERPOLATION
#endif

struct VSOutput {
    float4 pos : SV_Position;
    LC1_INTERPOLATION float3 clip_xyw;
    LC1_INTERPOLATION float3 world_position;
    LC1_INTERPOLATION float2 uv;
    LC1_INTERPOLATION float3 color;
    LC1_INTERPOLATION float3 world_normal;
    LC1_INTERPOLATION float4 world_tangent;
#ifdef LC1_WATER
    float4 water_profile;
#endif
};

[shader("vertex")]
VSOutput vertMain(VSInput input, uint vertex : SV_VertexID)
{
#ifndef LC1_WATER
    if (uint64_t(push_data.skin_influences) != 0)
        input = skin_vertex(input, push_data.skin_influences[vertex], push_data.skin_palette);
#endif
    ConstantBuffer<FrameBufferObject> frame_buffer =
        ResourceDescriptorHeap[push_data.frame_buffer_index];
    ConstantBuffer<CameraData> camera = ResourceDescriptorHeap[frame_buffer.camera_index];
    ConstantBuffer<ObjectData> object_data = ResourceDescriptorHeap[frame_buffer.object_data_index];
    VSOutput output;
#ifdef LC1_WATER
    output.water_profile = water_vertex(object_data.water, object_data.water_pitch,
                                      object_data.water_layer, object_data.water_layers,
                                      object_data.water_blend, object_data.regional_water != 0, input.uv,
                                      input.position, input.normal);
#endif
    // Read GLM's stored columns explicitly: whole-matrix loads through heap
    // (untyped Uniform) pointers are mishandled here; see docs/technical-design/external-defects.md.
    float4 world_position = object_data.model[0] * input.position.x +
                            object_data.model[1] * input.position.y +
                            object_data.model[2] * input.position.z + object_data.model[3];
    output.pos = world_to_clip(camera, world_position);
    output.clip_xyw = output.pos.xyw;
    output.world_position = world_position.xyz;
    output.uv = input.uv;
    output.color = input.color;
    output.world_normal = (object_data.normal_transform[0].xyz * input.normal.x +
                           object_data.normal_transform[1].xyz * input.normal.y +
                           object_data.normal_transform[2].xyz * input.normal.z);
    float handedness = dot(object_data.model[0].xyz,
                           cross(object_data.model[1].xyz, object_data.model[2].xyz)) < 0.0
                           ? -1.0
                           : 1.0;
    output.world_tangent = float4((object_data.model[0].xyz * input.tangent.x +
                                   object_data.model[1].xyz * input.tangent.y +
                                   object_data.model[2].xyz * input.tangent.z),
                                  input.tangent.w * handedness);
    return output;
}

[shader("fragment")]
[earlydepthstencil]
#ifdef LC1_PIXEL_SHADING
float4 fragMain(VSOutput input) : SV_TARGET
#else
float4 fragMain(VSOutput input, uint sample_index: SV_SampleIndex) : SV_TARGET
#endif
{
    ConstantBuffer<FrameBufferObject> frame_buffer =
        ResourceDescriptorHeap[push_data.frame_buffer_index];
    ConstantBuffer<CameraData> camera = ResourceDescriptorHeap[frame_buffer.camera_index];
    ConstantBuffer<LightsData> lights = ResourceDescriptorHeap[frame_buffer.lights_index];
#ifndef LC1_PIXEL_SHADING
    // Shader objects have no sampleShadingEnable state. A static SampleId read
    // enables full sample shading; evaluate UVs at that sample for texture detail.
    input.uv = EvaluateAttributeAtSample(input.uv, sample_index);
#endif
#ifdef LC1_WATER
    // A distant cell can cover a sample but miss the pixel centre. Extrapolating
    // depth there can invert Beer-Lambert attenuation and create red bloom.
    input.water_profile = EvaluateAttributeAtSample(input.water_profile, sample_index);
    input.world_position = EvaluateAttributeAtSample(input.world_position, sample_index);
    input.world_normal = EvaluateAttributeAtSample(input.world_normal, sample_index);
    input.color = EvaluateAttributeAtSample(input.color, sample_index);
#endif
    Material material = load_material(frame_buffer.material_index);
    uint4 visibility = uint4(0xffffffffu);
    if (frame_buffer.shadow_visibility_index != 0xffffffffu) {
        Texture2D<uint4> shadow_visibility_values = ResourceDescriptorHeap[frame_buffer.shadow_visibility_index];
        visibility = shadow_visibility_values.Load(int3(int2(input.pos.xy), 0));
    }
    float3 surface_normal =
        input.world_normal * rsqrt(max(dot(input.world_normal, input.world_normal), 1e-8));
    float3 normal = surface_normal;
    // Sample the primary plane once, outside projection-dependent control flow.
    bool projected = material.triplanar_scale > 0;
    float3 p = input.world_position * material.triplanar_scale;
    bool has_masks = projected && (material.flags & 2u) != 0;
    float2 masks = 0;
    if (has_masks)
        masks = ground_masks(material.metallic_roughness_texture, material.metallic_roughness_texture_sampler, p);
    float2 primary = projected ? float2(p.x, -p.z) : input.uv;
    float4 albedo = material.base_color_texture.Sample(material.base_color_texture_sampler, primary);
    float4 mr = material.metallic_roughness_texture.Sample(
        material.metallic_roughness_texture_sampler, primary);
    float3 w = projection_weights(surface_normal);
    float paving = has_masks ? saturate(input.uv.x) : 0;
    GroundDetail ground = {float2(0), 0};
    if (projected) {
        albedo = projected_texture(material.base_color_texture, material.base_color_texture_sampler,
                                   albedo, p, w);
        mr = projected_texture(material.metallic_roughness_texture,
                               material.metallic_roughness_texture_sampler, mr, p, w);
        if (has_masks)
            ground = ground_finish(masks, input.color, surface_normal, input.world_position.xz,
                                   fwidth(input.world_position.xz), paving, albedo, mr);
    }
    if (!dry_opaque && projected && frame_buffer.water_budget.w != 0 && frame_buffer.water_budget.z != 0) {
        float wet = wet_bank(frame_buffer.water_field, frame_buffer.water_budget.z, input.world_position);
        ground.dryness *= 1 - wet;
        albedo.rgb *= 1 - 0.44 * wet;
        // Damp paving retains its coarse finish beneath the waterline sheen.
        float wet_roughness = lerp(0.31, 0.55, paving);
        mr.g = lerp(mr.g, wet_roughness, wet);
    }
    if ((material.flags & 1u) != 0 && material.normal_scale > 0.0) {
        float3 texel = material.normal_texture.Sample(material.normal_texture_sampler, primary).rgb;
        if (projected)
            normal = projected_normal(material.normal_texture, material.normal_texture_sampler,
                                      texel, p, w, surface_normal, material.normal_scale, paving, ground.paving_slope);
        else
            normal = mapped_normal(surface_normal, input.world_tangent, texel, material.normal_scale);
    }
#ifdef LC1_WATER
    ConstantBuffer<ObjectData> surface = ResourceDescriptorHeap[frame_buffer.object_data_index];
    float3 glints = 0;
    float foam_coverage = 0;
    float bubble_density = 0;
    float2 flow = surface.regional_water != 0 ? input.water_profile.zw :
        current_at(frame_buffer.water_field, frame_buffer.water_budget.z, input.world_position);
    {
        float2 p = input.world_position.xz;
        float t = surface.water_time;
        float rapid = 1.0 - smoothstep(0.64, 0.995, surface_normal.y);
        // Filter each band as its wavelength becomes subpixel. Longer
        // waves remain visible across the river after the fine ripples fade.
        float footprint = max(length(ddx(input.world_position)), length(ddy(input.world_position)));
        float2 detail = 1 - smoothstep(float2(0.06, 0.018), float2(0.26, 0.086), footprint);
        float3 wave = moving_water(p, flow, t, detail);
        if (rapid > 0) {
            // XZ alone collapses a vertical fall to a line.
            float2 fall = float2(dot(p, float2(0.81, -0.59)), input.world_position.y);
            wave = lerp(wave, moving_water(fall, float2(0, -2.6), t, detail), rapid);
        }
        float resolved = 1 - smoothstep(0.35, 1.45, footprint);
        wave = lerp(float3(0, 0, 0.5), wave, resolved);
        float bank = input.water_profile.y * (1.0 - smoothstep(0.04, 0.5, input.water_profile.x));
        float crest = smoothstep(0.42, 0.86, wave.z);
        // Estimate entrained air from downhill transport. A standing slope or a
        // level pool alone cannot sustain a trail of bubbles.
        float descent = dot(flow, surface_normal.xz);
        bubble_density = frame_buffer.water_optics.w * smoothstep(0.015, 0.16, descent)
                       * (2.0 + 4.0 * crest);
        foam_coverage = saturate(frame_buffer.water_optics.w * (rapid * (0.24 + 0.72 * crest) + bank * crest * 0.44));
        // Diffuse lighting on the interface is used only for foam and entrained air.
        input.color = float3(0.68);
        normal = normalize(normal + float3(wave.x, 0, wave.y) * lerp(ripple_slope, 0.135, rapid) * frame_buffer.water_optics.z);
    }
#endif
    float3 base_color = saturate(albedo.rgb * material.base_color_factor.rgb * input.color);
#ifndef LC1_WATER
    float3 bed_motion = 0;
    float column_depth = dry_opaque ? 0.0 : frame_buffer.water_detail.y;
    if (column_depth > 0 && has_masks) {
        WaterSample bed = water_at(frame_buffer.water_field, frame_buffer.water_budget.z,
                                   int2(round(input.world_position.xz * 4)), input.world_position.y, false);
        if (bed.motion.z > 0 && abs(input.world_position.y - bed.motion.w) < 0.5) {
            ground.dryness = 0;
            bed_motion = bed.motion.xyz;
            base_color = submerged_ground(base_color, input.world_position, surface_normal, masks,
                                          mr.r, bed.motion.z, distance(camera.position.xyz, input.world_position));
        }
    }
    // UV.y carries the grass and soil fraction, including transitions to rock and paving.
    float specular_weight = 1.0 - 0.35 * saturate(input.uv.y) * ground.dryness;
#endif
    float metallic = saturate(material.metallic_factor * mr.b);
    float roughness = saturate(material.roughtness_factor * mr.g);
    float3 to_view = camera.position.xyz - input.world_position;
    float3 view_direction = to_view * rsqrt(max(dot(to_view, to_view), 1e-8));
    float3 facing_normal = surface_normal;
#ifndef LC1_WATER
    if (projected) {
        // At a convex crest, interpolated and mapped normals can point past
        // the silhouette even on a front-facing triangle. Recover its plane
        // for grazing views, retaining the visibility pass's light-side test.
        float3 plane = cross(ddx(input.world_position), ddy(input.world_position));
        if (dot(plane, view_direction) < 0.0)
            plane = -plane;
        float area_squared = dot(plane, plane);
        if (area_squared > 0.0) {
            facing_normal = plane * rsqrt(area_squared);
            float facing = smoothstep(0.0, 0.12, dot(normal, view_direction));
            normal = normalize(lerp(facing_normal, normal, facing));
        }
    }
#endif
    // Direct lighting until IBL is added. Emission is independent of shadows.
    float3 color = 0;
    if (any(material.emissive_factor != 0))
        color = material.emissive_texture.Sample(material.emissive_texture_sampler, input.uv).rgb *
                material.emissive_factor;
    if (frame_buffer.diffuse_gi_index != 0xffffffffu) {
        float3 irradiance = ddgi_screen_irradiance<!dry_opaque>(
            frame_buffer.diffuse_gi_index, input.pos.xy, input.world_position, surface_normal);
        color += irradiance * base_color * (1.0 - metallic) / 3.14159265359;
    }
    else {
        // Cosine-weighted integral of a uniform upper hemisphere, divided by pi.
        float sky_fraction = 0.5 * (1.0 + normal.y);
        color += frame_buffer.sky_radiance.rgb * sky_fraction * base_color * (1.0 - metallic);
    }
    bool clustered = uint64_t(lights.clusters) != 0;
    uint cell = 0;
    if (clustered) {
        float depth = input.clip_xyw.z;
        float2 uv = input.clip_xyw.xy / depth * 0.5 + 0.5;
        cell = cluster_index(uint3(cluster_tile(uv), cluster_slice(depth)));
    }
    for (uint base = 0; base < lights.count; base += 32) {
        uint mask = 0xffffffffu >> (32 - min(32u, lights.count - base));
        if (clustered)
            mask = lights.clusters[cell + (base / 32) * cluster_dim.x * cluster_dim.y * cluster_dim.z];
        while (mask != 0) {
            uint i = base + firstbitlow(mask);
            mask &= mask - 1;
            float shadow = i < lights.shadow_count ? unpack_visibility(visibility, i) : 1.0;
            if (shadow == 0.0)
                continue;
            // Read fields before passing the light by value: nested arrays read
            // through a heap ConstantBuffer are mishandled; see docs/technical-design/external-defects.md.
            Light light;
            light.position = lights.lights[i].position;
            light.type = lights.lights[i].type;
            light.direction = lights.lights[i].direction;
            light.radius = lights.lights[i].radius;
            light.color = lights.lights[i].color;
            light.intensity = lights.lights[i].intensity;
            light.spot_angles = lights.lights[i].spot_angles;
            light.shadow_sample_count = lights.lights[i].shadow_sample_count;
            light.range = lights.lights[i].range;
            LightSample sample = sample_light(light, input.world_position);
            float n_dot_l = saturate(dot(normal, sample.direction));
            // Visibility uses the unperturbed normal. Do not let a normal map light
            // the back of that surface using a skipped/default-white shadow value.
            if (!any(sample.radiance > 0.0) || n_dot_l <= 0.0 ||
                dot(surface_normal, sample.direction) <= 0.0 ||
                dot(facing_normal, view_direction) <= 0.0)
                continue;

#ifdef LC1_WATER
            // Direct highlights belong at the interface, outside the absorbing path.
            float3 brdf = evaluate_pbr(float3(0.02037), 1, roughness, normal, view_direction, sample.direction);
            glints += shadow * sample.radiance * brdf * n_dot_l;
            color += shadow * sample.radiance * base_color * (n_dot_l / pi);
#else
            float3 brdf = evaluate_pbr(base_color, metallic, roughness, normal, view_direction,
                                       sample.direction, specular_weight);
            float direct = shadow * n_dot_l;
            if (bed_motion.z > 0 && light.type == 0 && direct > 0)
                direct *= bed_focus(input.world_position, sample.direction, bed_motion.z,
                                    frame_buffer.water_detail.z, bed_motion.xy, frame_buffer.water_optics.z,
                                    frame_buffer.water_detail.x);
            color += direct * sample.radiance * brdf;
#endif
        }
    }

#ifdef LC1_WATER
    bool underwater = dot(view_direction, surface_normal) < 0;
    float3 n = underwater ? -normal : normal;
    if (dot(n, view_direction) <= 0)
        n = underwater ? -surface_normal : surface_normal;
    float cosine = saturate(dot(n, view_direction));
    float3 incident = -view_direction;
    float3 reflected = reflect(incident, n);
    float3 transmitted = refract(incident, n, underwater ? 1.333 : 1.0 / 1.333);
    float fresnel = 0.02037 + 0.97963 * pow(1.0 - cosine, 5.0);
    bool internal = dot(transmitted, transmitted) < 1e-6;
    if (internal)
        fresnel = 1;
    float4 caustic = float4(surface.water_time, frame_buffer.water_detail.x, flow);
    float3 mirror = water_path(input.world_position, reflected, underwater,
                               input.water_profile.x, caustic);
    float3 through = 0;
    if (!internal)
        through = water_path(input.world_position, transmitted, !underwater,
                             input.water_profile.x, caustic);
    float3 foam = color + frame_buffer.sky_radiance.rgb * 0.45;
    // Bubbles scatter the transmitted light in the top 40 cm of the rapid.
    // Keep the reflected branch and the surface foam separate.
    if (!underwater) {
        float layer = min(input.water_profile.x, 0.4);
        float path = layer / max(0.23, -transmitted.y);
        through = lerp(foam, through, exp(-bubble_density * path));
    }
    color = lerp(lerp(through, mirror, fresnel) + glints, foam, foam_coverage);
    if (underwater)
        color = in_water(camera.position.xyz, incident, length(to_view), color);
#else
    // The nearer water interface, if any, replaces this opaque fragment
    // and integrates its own camera segment in the water pass.
    if (column_depth > 0)
        color = in_water(camera.position.xyz, -view_direction, length(to_view), color);
#endif
    if (camera.fog_radiance.w > 0) {
        float distance = length(to_view);
        float amount = smoothstep(camera.fog_distances.x, camera.fog_distances.y, distance);
        color = lerp(color, camera.fog_radiance.rgb, amount);
    }
    return float4(min(color, float3(65504.0)), 1);
}
