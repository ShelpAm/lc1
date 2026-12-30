import modules.sky_gradient;
import modules.water_detail;
import modules.triplanar;
import ddgi_emission;
import ddgi_common;
import frame_uniforms;
import lights;
import ray_shadows;

// RGB is outgoing radiance. W is the hit distance, or limit on a miss.
// Probe rays retain negative distances for backfaces inside solid geometry.
float4 trace_scene(uint64_t address, DdgiGeometry *meshes, uint lights_index,
                   float3 origin, float3 direction, float limit, float3 background,
                   float3 ambient, bool optical, bool shadows, float4 caustic, float wave_strength, float water_depth = 0)
{
    RaytracingAccelerationStructure scene = RaytracingAccelerationStructure(address);
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    // Water is absent from the TLAS. A bias would skip the bed at the shoreline.
    ray.TMin = optical ? 0.0 : 0.002;
    ray.TMax = limit;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() == COMMITTED_NOTHING)
    {
        // Match the bright horizon of the visible sky on unobstructed air rays.
        if (optical && water_depth == 0 && direction.y > 0)
            background = sky_gradient(background, exp(-4.0 * direction.y));
        return float4(background, ray.TMax);
    }

    uint instance = query.CommittedInstanceID();
    DdgiGeometry geometry = meshes[instance];
    uint triangle = query.CommittedPrimitiveIndex() * 3u;
    uint a = ddgi_index_at(geometry, triangle);
    uint b = ddgi_index_at(geometry, triangle + 1u);
    uint c = ddgi_index_at(geometry, triangle + 2u);
    float2 bary = query.CommittedTriangleBarycentrics();
    float3 weights = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
    ConstantBuffer<ObjectData> object = ResourceDescriptorHeap[NonUniformResourceIndex(geometry.object_index)];
    float3 pa = ddgi_vertex3(geometry, a, 0);
    float3 pb = ddgi_vertex3(geometry, b, 0);
    float3 pc = ddgi_vertex3(geometry, c, 0);
    float3 face = cross(pb - pa, pc - pa);
    float3 geometric_normal = normalize(object.normal_transform[0].xyz * face.x +
                                       object.normal_transform[1].xyz * face.y +
                                       object.normal_transform[2].xyz * face.z);
    float distance = query.CommittedRayT();
    if (!optical && dot(geometric_normal, direction) > 0.0)
        return float4(0, 0, 0, -distance); // Backface: classify interior probes, do not emit.
    float3 n = ddgi_vertex3(geometry, a, 3) * weights.x +
               ddgi_vertex3(geometry, b, 3) * weights.y + ddgi_vertex3(geometry, c, 3) * weights.z;
    float3 normal = normalize(object.normal_transform[0].xyz * n.x +
                             object.normal_transform[1].xyz * n.y + object.normal_transform[2].xyz * n.z);
    float3 vertex_color = ddgi_vertex3(geometry, a, 6) * weights.x +
                          ddgi_vertex3(geometry, b, 6) * weights.y +
                          ddgi_vertex3(geometry, c, 6) * weights.z;
    float2 uv = ddgi_vertex3(geometry, a, 9).xy * weights.x +
                ddgi_vertex3(geometry, b, 9).xy * weights.y +
                ddgi_vertex3(geometry, c, 9).xy * weights.z;
    Material material = load_material(NonUniformResourceIndex(geometry.material_index));
    float3 position = origin + direction * distance;
    // Sample the primary plane once, outside projection-dependent control flow.
    bool projected = material.triplanar_scale > 0;
    float3 p = position * material.triplanar_scale;
    bool has_masks = projected && (material.flags & 2u) != 0;
    float2 masks = 0;
    if (has_masks)
        masks = ground_masks(material.metallic_roughness_texture, material.metallic_roughness_texture_sampler, p);
    float2 primary = projected ? float2(p.x, -p.z) : uv;
    float4 albedo = material.base_color_texture.SampleLevel(material.base_color_texture_sampler, primary, 0);
    float4 mr = material.metallic_roughness_texture.SampleLevel(
        material.metallic_roughness_texture_sampler, primary, 0);
    float3 w = projection_weights(normal);
    if (projected) {
        albedo = projected_texture(material.base_color_texture, material.base_color_texture_sampler,
                                   albedo, p, w);
        mr = projected_texture(material.metallic_roughness_texture,
                               material.metallic_roughness_texture_sampler, mr, p, w);
        if (has_masks)
            ground_finish(masks, vertex_color, normal, position.xz, float2(0), saturate(uv.x), albedo, mr);
    }
    float3 base_color = saturate(material.base_color_factor.rgb * vertex_color * albedo.rgb);
    if (has_masks && water_depth > 0) {
        base_color = submerged_ground(base_color, position, normal, masks, mr.r, water_depth, distance);
    }
    float metallic = saturate(material.metallic_factor * mr.b);
    // DDGI integrates emitters separately. Optical hits see them directly.
    float3 radiance = float3(0);
    if (optical) {
        if (dot(geometric_normal, direction) > 0.0) {
            normal = -normal;
            geometric_normal = -geometric_normal;
        }
        radiance = material.emissive_texture.SampleLevel(material.emissive_texture_sampler, uv, 0).rgb *
                   material.emissive_factor;
        radiance += ambient * base_color * (1 - metallic) * (0.5 + 0.5 * normal.y);
    }
    ConstantBuffer<LightsData> lights = ResourceDescriptorHeap[lights_index];
    float bias = max(0.002, max(max(abs(position.x), abs(position.y)), abs(position.z)) * 2e-6);
    for (uint i = 0; i < lights.count; ++i) {
        Light light;
        light.position = lights.lights[i].position;
        light.type = lights.lights[i].type;
        light.direction = lights.lights[i].direction;
        light.radius = lights.lights[i].radius;
        light.color = lights.lights[i].color;
        light.intensity = lights.lights[i].intensity;
        light.spot_angles = lights.lights[i].spot_angles;
        light.shadow_sample_count = 1;
        light.range = lights.lights[i].range;
        LightSample sample = sample_light(light, position);
        float cosine = saturate(dot(normal, sample.direction));
        if (cosine <= 0.0 || dot(geometric_normal, sample.direction) <= 0.0 || !any(sample.radiance > 0.0))
            continue;
        float max_distance = light.type == 0 ? 1e7 : max(length(light.position - position) - bias, 0.0);
        float visibility = shadows && i < lights.shadow_count ? trace_shadow_visibility(scene, position + geometric_normal * bias,
                                                   sample.direction, max_distance) : 1.0;
        float focus = 1.0;
        float depth = origin.y - position.y;
        if (caustic.y > 0 && light.type == 0 && visibility > 0)
            focus = bed_focus(position, sample.direction, depth, caustic.x, caustic.zw,
                              wave_strength, caustic.y);
        radiance += focus * base_color * (1.0 - metallic) * sample.radiance * (cosine * visibility / 3.14159265359);
    }
    return float4(min(radiance, float3(65504.0)), distance);
}
