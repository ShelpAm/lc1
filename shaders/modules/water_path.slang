// Follow the dominant branch at subsequent crossings; evaluate the other
// branch once. The traversal budget bounds work even under total reflection.
float3 water_path(float3 origin, float3 direction, bool submerged,
                  float depth, float4 caustic)
{
    ConstantBuffer<FrameBufferObject> frame = ResourceDescriptorHeap[push_data.frame_buffer_index];
    DdgiGeometry *meshes = (DdgiGeometry *)frame.geometry;
    bool shadows = frame.shadow_visibility_index != 0xffffffffu;
    float3 accumulated = 0;
    float3 weight = 1;
    float limit = frame.water_detail.w;
    [loop]
    for (uint bounce = 1; bounce <= frame.water_budget.x; ++bounce) {
        float4 hit = trace_scene(frame.scene, meshes, frame.lights_index, origin, direction,
                                 limit, frame.sky_color.rgb, frame.sky_radiance.rgb, true,
                                 shadows, submerged ? caustic : float4(0), frame.water_optics.z, submerged ? depth : 0);
        float crossing = 0;
        float3 n = 0;
        if (bounce < frame.water_budget.x) {
            // Search the quarter-metre surface field before the opaque hit.
            // Require a sign change between adjacent wet samples, not a dry bank.
            float previous = 0;
            float last_distance = 0;
            float d = 0.2;
            [loop]
            for (int i = 0; i < 14; ++i) {
                if (d >= hit.w || d > 9.6) break;
                float3 p = origin + direction * d;
                WaterSample s = water_at(frame.water_field, frame.water_budget.z,
                                         int2(round(p.xz * 4)), p.y, false);
                float signed_height = (p.y - s.position.z) * (submerged ? -1 : 1);
                if (s.motion.z < 0.005) break;
                if (previous > 0 && signed_height <= 0) {
                    crossing = lerp(last_distance, d, previous / (previous - signed_height));
                    float2 wave = moving_water(p.xz, s.motion.xy, caustic.x).xy * frame.water_optics.z;
                    n = normalize(float3(ripple_slope * wave.x, 1, ripple_slope * wave.y)) * (submerged ? -1 : 1);
                    if (dot(n, direction) >= 0) n = -direction;
                    caustic.zw = s.motion.xy;
                    depth = s.motion.z;
                    break;
                }
                previous = signed_height;
                last_distance = d;
                // Resolve the near field at sub-cell spacing, then take larger
                // steps as the ray moves away from the surface.
                d += d < 0.6 ? 0.2 : clamp(0.2 + abs(signed_height) * 0.65, 0.25, 1.4);
            }
        }
        if (crossing == 0) {
            float travel = hit.w < limit ? hit.w : depth / max(0.23, abs(direction.y));
            float3 radiance = submerged ? in_water(origin, direction, travel, hit.rgb) : hit.rgb;
            return accumulated + weight * radiance;
        }
        if (submerged) {
            accumulated += weight * in_water(origin, direction, crossing, float3(0));
            float sigma = frame.water_budget.y > 0 ? frame.water_optics.y : 0;
            weight *= exp(-(water_absorption_rgb * frame.water_optics.x + sigma) * crossing);
        }
        origin += direction * (crossing + 0.002);
        float3 mirror = reflect(direction, n);
        float3 through = refract(direction, n, submerged ? 1.333 : 1.0 / 1.333);
        float f = 0.02037 + 0.97963 * pow(1 - saturate(-dot(direction, n)), 5.0);
        if (dot(through, through) < 1e-6) f = 1;
        bool follow_mirror = f >= 0.5;
        if (f < 1) {
            float3 secondary = follow_mirror ? through : mirror;
            bool wet = follow_mirror ? !submerged : submerged;
            float4 other = trace_scene(frame.scene, meshes, frame.lights_index, origin, secondary,
                                       limit, frame.sky_color.rgb, frame.sky_radiance.rgb, true,
                                       shadows, wet ? caustic : float4(0), frame.water_optics.z, wet ? depth : 0);
            float3 light = wet ? in_water(origin, secondary, min(other.w, 12.0), other.rgb) : other.rgb;
            accumulated += weight * min(f, 1 - f) * light;
        }
        weight *= max(f, 1 - f);
        direction = follow_mirror ? mirror : through;
        if (!follow_mirror) submerged = !submerged;
    }
    return accumulated;
}
