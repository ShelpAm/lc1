// Blend world-space projections continuously across the lip and walls of a cut.
float3 projection_weights(float3 n)
{
    float3 w = n * n;
    w *= w;
    return w / max(w.x + w.y + w.z, 1e-8);
}

float4 projected_texture(Texture2D<float4> image, SamplerState state, float4 top, float3 p, float3 w)
{
    float4 value = top * w.y;
    if (w.x > 0)
        value += image.SampleLevel(state, p.zy, 0) * w.x;
    if (w.z > 0)
        value += image.SampleLevel(state, p.xy, 0) * w.z;
    return value;
}

float2 map_slope(float3 texel)
{
    float3 local = texel * 2.0 - 1.0;
    return local.xy / max(local.z, 1.0 / 255.0);
}

// Convert each map's tangent-plane slope into a world-space gradient.
// Project the blend onto the actual surface so a neutral map preserves n.
float3 projected_normal(Texture2D<float4> image, SamplerState state, float3 top, float3 p, float3 w,
                        float3 n, float scale, float paving, float2 paving_slope)
{
    float2 y = map_slope(top);
    float3 slope = float3(y.x, 0, -y.y) * w.y;
    if (w.x > 0) {
        float2 x = map_slope(image.SampleLevel(state, p.zy, 0).rgb);
        slope += float3(0, x.y, x.x) * w.x;
    }
    if (w.z > 0) {
        float2 z = map_slope(image.SampleLevel(state, p.xy, 0).rgb);
        slope += float3(z, 0) * w.z;
    }
    slope = lerp(slope, float3(paving_slope.x, 0, paving_slope.y), paving);
    return normalize(n + (slope - n * dot(n, slope)) * scale);
}

// MR.r and MR.a hold periodic earth masks. A second, oblique domain breaks
// the four-metre repeat and keeps colour and relief aligned on vertical cuts.
float2 ground_masks(Texture2D<float4> image, SamplerState state, inout float3 p)
{
    float2 q = float2(p.x + 0.37 * p.y, p.z - 0.61 * p.y);
    float2 broad = image.SampleLevel(state, float2(0.177*q.x + 0.121*q.y, -0.121*q.x + 0.177*q.y), 1).ra;
    float2 local = image.SampleLevel(state, float2(-0.41*q.x + 0.36*q.y, 0.36*q.x + 0.41*q.y) + broad.x * 0.06, 1).ra;
    p += (float3(broad.x, local.x, broad.y) - 0.5) * float3(0.16, 0.07, 0.038);
    return float2(0.58*broad.x + 0.42*local.x, 0.55*broad.y + 0.45*local.y);
}

float3 stone_random(float2 cell)
{
    float3 seed = frac(cell.xyx * float3(0.1031, 0.1030, 0.0973));
    seed += dot(seed, seed.yzx + 33.33);
    return frac((seed.xxy + seed.yzz) * seed.zyx);
}

// Vary the shared joint within each pair of courses or slabs. The sign
// gives the outward direction of the nearest edge along this axis.
float paving_edge(float position, float span, float seed, out float index)
{
    float pair = floor(position / span);
    float split = span * lerp(0.34, 0.66, stone_random(float2(pair, seed)).y);
    float local = position - pair * span;
    bool second = local >= split;
    index = pair * 2 + (second ? 1 : 0);
    float left = local - (second ? split : 0);
    float right = (second ? span : split) - local;
    return left < right ? -left : right;
}

float2 stone_paving(float2 xz, float2 footprint, float2 masks, float coverage,
                    inout float4 albedo, inout float4 mr)
{
    // Anchor the courses in metres across terrain pages. R and A are noise,
    // independent of the earth colour, roughness and gravel normal map.
    float2 grain = mr.ra - 0.5;
    float2 p = xz + 0.12 * (masks - 0.5) + 0.05 * grain;
    float row, column;
    float dz = paving_edge(p.y, 0.82, 13, row);
    float dx = paving_edge(p.x + stone_random(float2(row, 7)).x * 1.36, 1.36, row, column);
    float3 slab = stone_random(float2(column, row));

    // Rounded, chipped edges. Filter the joint across its projected width
    // and fade the bevel once it is smaller than a pixel.
    float2 corner = max(0.05 - abs(float2(dx, dz)), 0);
    float distance = length(corner);
    float2 outward = sign(float2(dx, dz)) * corner / max(distance, 1e-5);
    float edge = 0.05 - distance - 0.022 * grain.y;
    float filter = dot(abs(outward), footprint);
    float joint = (1 - smoothstep(0.003, 0.013 + 0.5 * filter, edge)) * 0.016 / (0.016 + filter);
    float bevel = smoothstep(0.002, 0.012, edge) * (1 - smoothstep(0.012, 0.032, edge));
    float detail = 1 - smoothstep(0.06, 0.32, max(footprint.x, footprint.y));
    float3 stone = lerp(float3(0.45, 0.46, 0.45), float3(0.72, 0.63, 0.53), slab.x);
    float pits = smoothstep(0.15, 0.32, abs(grain.y));
    stone *= 0.78 + 0.26 * slab.y + 0.46 * grain.x + 0.55 * grain.y - 0.38 * pits;
    stone = lerp(stone, float3(0.105, 0.088, 0.065), joint);
    stone = lerp(float3(0.49, 0.46, 0.41), stone, detail) * (0.76 + 0.48 * masks.x);
    albedo.rgb = lerp(albedo.rgb, stone, coverage);
    mr.g = lerp(mr.g, 0.9 + 0.06 * joint, coverage);
    return detail * (0.24 * outward * bevel * (1 - smoothstep(0.006, 0.045, filter))
                     + 0.10 * grain + 0.022 * (slab.yz - 0.5));
}

struct GroundDetail {
    float2 paving_slope;
    float dryness;
};

GroundDetail ground_finish(float2 masks, float3 tint, float3 n, float2 xz, float2 footprint, float paving,
                           inout float4 albedo, inout float4 mr)
{
    float turf = smoothstep(0.015, 0.105, tint.g - tint.r) * smoothstep(0.55, 0.92, n.y);
    float dry = smoothstep(0.32, 0.68, masks.x + 0.38*(masks.y-0.5));
    float mottling = smoothstep(0.29, 0.71, masks.y + 0.4*(mr.r-0.5));
    float3 earth = lerp(float3(0.64,0.57,0.46), float3(1.16,1.08,0.93), dry);
    float3 meadow = lerp(float3(0.48,0.62,0.48), float3(1.65,1.13,0.66), dry);
    float3 weathering = lerp(earth, meadow, turf);
    float stone = 1.0 - smoothstep(0.48, 0.88, abs(n.y));
    weathering = lerp(weathering, lerp(float3(0.73,0.76,0.79), float3(1.18,1.11,1.0), dry), stone);
    // The cold, bright snow tint should not inherit the brown turf pattern.
    float snow = saturate((tint.b - 0.34) / 1.51) * smoothstep(0.04, 0.25, tint.b - tint.r);
    albedo.rgb = lerp(albedo.rgb * weathering * lerp(0.86,1.10,mottling),
                      float3(0.86, 0.91, 0.96) * lerp(0.94, 1.0, mottling), snow);
    float damp = (1.0 - dry) * (1.0 - turf);
    mr.g = clamp(mr.g - damp * 0.18 + turf * 0.1, 0.55, 1.0);
    float2 slope = 0;
    if (paving > 0)
        slope = stone_paving(xz, footprint, masks, paving, albedo, mr);
    return {slope, 1.0 - damp};
}

float3 submerged_ground(float3 base_color, float3 position, float3 normal, float2 masks,
                        float grain, float water_depth, float distance)
{
    // Keep steep walls rocky. The bed grades from gravel to fine silt
    // where the floor levels out. Use world coordinates so it stays put.
    float cover = smoothstep(0.08, 0.75, water_depth) * smoothstep(0.46, 0.92, normal.y);
    float silt = smoothstep(0.25, 0.8, masks.x + 0.35 * (normal.y - 0.8));
    float3 sand = lerp(float3(0.39, 0.345, 0.25), float3(0.155, 0.15, 0.11), silt);
    sand *= 0.65 + 0.7 * masks.y + 0.28 * (grain - 0.5);
    float2 q = position.xz * float2(6.5, 8.5) + 0.22 * sin(position.zx * 3.0);
    float3 rnd = stone_random(floor(q));
    float2 offset = frac(q) - 0.5 + 0.26 * (rnd.xy - 0.5);
    float stone = 1 - smoothstep(0.1, 0.36, length(offset) + 0.16 * rnd.z);
    float3 gravel = lerp(float3(0.085, 0.082, 0.07), float3(0.37, 0.36, 0.31), rnd.z);
    float detail = 1 - smoothstep(5.0, 14.0, distance);
    return lerp(base_color, lerp(sand, gravel, stone * detail * (1 - silt)), cover);
}
