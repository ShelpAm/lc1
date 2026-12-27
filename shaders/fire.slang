#include "fire-common.slang"
#include "scene-depth.slang"

// All camera vectors are in the source's local flow coordinates.
struct FireView {
    float4 eye_time;
    float4 forward_step;
    float4 right;
    float4 up;
    float4 rect;
    float4 projection;
    float4 *flow;
    Spark *sparks;
    uint depth;
    float phase;
    float base;
    float strength;
};
[[vk::push_constant]] ConstantBuffer<FireView> fire;

struct Varying {
    float4 position : SV_Position;
    float2 uv;
    nointerpolation float4 spark;
};

// Invert the local ray basis for the few live spark vertices. It need not
// be orthonormal: the emitter can stretch the plume or lean away from motion.
float3 camera_offset(float3 offset)
{
    float3 x = cross(fire.up.xyz, fire.forward_step.xyz);
    float3 y = cross(fire.forward_step.xyz, fire.right.xyz);
    float3 z = cross(fire.right.xyz, fire.up.xyz);
    return float3(dot(x, offset), dot(y, offset), dot(z, offset)) / dot(x, fire.right.xyz);
}

[shader("vertex")]
Varying vertMain(uint id : SV_VertexID, uint instance : SV_InstanceID)
{
    float2 corners[6] = {float2(-1,-1), float2(1,-1), float2(1,1),
                         float2(-1,-1), float2(1,1), float2(-1,1)};
    float2 corner = corners[id];
    Varying output;
    output.spark = 0;
    if (instance == 0) {
        // Only rasterize the projection of this volume, including when the camera is inside.
        output.uv = lerp(fire.rect.xy, fire.rect.zw, 0.5 * (corner + 1.0));
        output.position = float4(output.uv, 0.5, 1);
        return output;
    }

    uint index = (instance - 1 + uint(fire.phase * 256.0)) % 256;
    Spark s = fire.sparks[index];
    float3 offset = camera_offset(s.pos.xyz - fire.eye_time.xyz);
    float distance = offset.z;
    if (s.pos.w <= 0.0 || distance <= 0.0 || s.pos.y < fire.base) {
        output.position = float4(0, 0, -1, 1);
        output.uv = 0;
        return output;
    }
    float2 tan_half_fov = float2(fire.right.w, fire.up.w);
    float2 center = offset.xy / (distance * tan_half_fov);
    float2 scale = fire.projection.zw * 0.5;
    float3 tail = offset - camera_offset(s.vel.xyz) * (0.002 + 0.004 * s.vel.w);
    float2 motion = (center - tail.xy / (max(0.001, tail.z) * tan_half_fov)) * scale;
    float size = max(0.56, 0.0015 * scale.y / distance) * (0.74 + 1.43 * s.vel.w * s.vel.w);
    float2 dir = normalize(motion + 0.00001);
    float stretch = length(motion) * 0.62 / size;
    output.uv = corner * float2(stretch + 3.1, 3.1);
    float2 pixel = size * (dir * output.uv.x + float2(-dir.y, dir.x) * output.uv.y);
    output.position = float4(center + pixel / scale,
                             fire.projection.y / distance - fire.projection.x, 1);
    output.spark = float4(stretch, s.pos.w, s.vel.w, 1);
    return output;
}

// Three decorrelated values from the same eight lattice lookups.
float3 jitter_at(uint cell)
{
    uint bits = fire_hash(cell);
    return float3(bits & 255, (bits >> 8) & 255, bits >> 16) / 255.0 - 0.5;
}

float3 turbulence(float3 p)
{
    float3 w = frac(p);
    w = w * w * (3.0 - 2.0 * w);
    uint k = uint(int(dot(floor(p), float3(1, 137, 2441))));
    float3 a = lerp(jitter_at(k), jitter_at(k + 1), w.x);
    float3 b = lerp(jitter_at(k + 137), jitter_at(k + 138), w.x);
    float3 c = lerp(jitter_at(k + 2441), jitter_at(k + 2442), w.x);
    float3 d = lerp(jitter_at(k + 2578), jitter_at(k + 2579), w.x);
    return lerp(lerp(a, b, w.y), lerp(c, d, w.y), w.z);
}

float4 march_fire(float3 ray, float depth, float2 pixel)
{
    // Vulkan depth maps to axial view distance. Convert it to ray length before
    // clipping the interval against the wood, terrain or an intervening character.
    float3 eye = fire.eye_time.xyz;
    float3 half_extent = float3(grid_size) * (cell_size * 0.5);
    float3 relative = eye - float3(0, half_extent.y, 0);
    relative.y -= fire.base * 0.5;
    half_extent.y -= fire.base * 0.5;
    float3 near_box = (-half_extent - relative) / (ray + 1e-8);
    float3 far_box = (half_extent - relative) / (ray + 1e-8);
    float3 lo = min(near_box, far_box);
    float3 hi = max(near_box, far_box);
    float first = max(max(lo.x, lo.y), max(lo.z, fire.projection.y / fire.projection.x));
    float last = min(min(hi.x, hi.y), hi.z);
    if (depth + fire.projection.x < 0.0)
        last = min(last, fire.projection.y / (depth + fire.projection.x));
    if (last <= first)
        return 0;

    float ray_length = length(ray);
    ray /= ray_length;
    last *= ray_length;
    float step_size = fire.forward_step.w;
    float jitter = frac(52.982 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float t = first * ray_length + step_size * jitter;
    float3 radiance = 0;
    float transmittance = 1;
    float3 drift = fire.eye_time.w * float3(-2.4, -14, 0.83) + fire.phase * 17;

    [loop]
    while (t < last) {
        float3 p = eye + ray * t;
        float3 cell = (p - grid_origin) / cell_size;
        int3 nearest = clamp(int3(cell + 0.5), 0, grid_size - 1);
        float heat = fire.flow[cell_index(nearest)].w;
        float height = p.y - fire.base;
        // Replace the gaps between campfire logs at a solid torch head or hearth.
        float fuel = fire.base > 0 ? saturate(1.0 - 5.5 * height - 12.5 * dot(p.xz, p.xz)) : 0;
        if (max(heat, fuel) < 0.001) {
            t += 1.6 * cell_size;
            continue;
        }

        // The solver transports heat. Sub-cell eddies break up its luminous
        // mixing layer without moving the heat sources through the logs.
        float3 r = p * float3(13, 8.3, 13) + drift;
        float3 warp = turbulence(r);
        float3 ripple = turbulence(r * 2.38 + 1.6 * warp);
        float3 eddy = warp * 0.021 + 0.013 * ripple;
        float4 air = sample_flow(fire.flow, cell + eddy / cell_size);
        float detail = ripple.z;
        // Suppress subpixel turbulence before it aliases on distant torches.
        float fine = 0;
        if (step_size < 0.025)
            fine = (noise3(r * 4.85 + 3.1 * warp + 0.53 * air.xyz) - 0.5) *
                   (1.0 - smoothstep(0.012, 0.025, step_size));
        float h = air.w * (1 + 0.84 * detail + 0.38 * fine);
        if (fire.base > 0) {
            float root = smoothstep(0.0, 0.068, height);
            h = max(h * root, fuel * smoothstep(0.0, 0.045, height) * (0.86 + 0.3 * detail));
        }
        float layer = (h - 0.371 - 0.065 * warp.y - 0.072 * detail) * 21;
        float hot = smoothstep(0.35, 0.71, h);
        float3 color = lerp(float3(4.4, 0.084, 0.001), float3(8.5, 1.16, 0.009),
                            smoothstep(0.118, 0.32, h));
        color = lerp(color, float3(16, 6, 0.47), hot);
        float flame = (0.28 + 7.1 * exp(-layer * layer) + 1.95 * hot) * smoothstep(0.124, 0.3, h);
        float smoke = smoothstep(0.003, 0.053, air.w) * (1 - smoothstep(0.055, 0.18, air.w)) * 0.65;
        float3 light = float3(0.054, 0.059, 0.078) +
                       float3(0.44, 0.14, 0.056) * exp(-max(p.y - 0.34, 0.0) * 7);
        float3 source = color * flame * 0.91 + smoke * light;
        source += float3(0.063, 0.27, 1.39) * (1 - smoothstep(0.173, 0.354, p.y)) *
                  smoothstep(0.4, 0.7, h) * 2.8;
        float ds = min(step_size, last - t);
        radiance += source * transmittance * ds;
        transmittance *= exp(-(flame * 0.69 + smoke) * ds);
        t += step_size;
    }
    // GraphicsState uses straight alpha.
    float alpha = 1 - transmittance;
    return float4(radiance / max(alpha, 0.00001), alpha * fire.strength);
}

[shader("fragment")]
float4 fragMain(Varying input) : SV_Target
{
    Texture2DMS<float> scene_depth = ResourceDescriptorHeap[fire.depth];
    uint width, height, count;
    scene_depth.GetDimensions(width, height, count);
    float depth = nearest_depth(scene_depth, int2(input.position.xy), count);
    if (input.spark.w > 0) {
        if (input.position.z >= depth)
            return 0;
        float2 delta = float2(max(abs(input.uv.x) - input.spark.x, 0.0), input.uv.y);
        float r2 = dot(delta, delta);
        float alpha = 0.74 * exp(-r2 * 3.3) + 0.21 * exp(-r2 * 0.58);
        float k = input.spark.z;
        float h = (0.47 + 0.65 * k) * saturate(input.spark.y * 2.8) *
                  (0.84 + 0.16 * sin(29 * fire.eye_time.w + 17 * k));
        return float4(float3(13, 1.6 + 1.15 * k, 0.05) * h, alpha * h * fire.strength);
    }
    float3 ray = fire.forward_step.xyz + input.uv.x * fire.right.xyz * fire.right.w +
                 input.uv.y * fire.up.xyz * fire.up.w;
    return march_fire(ray, depth, input.position.xy);
}
