static const float ripple_slope = 0.095;

// A smooth height field and its analytic slope. Each vertex of the
// triangular lattice contributes only inside its own circular support.
float3 wave_corner(int2 cell, float2 offset)
{
    uint h = uint(cell.x) * 0x9e3779b9u + uint(cell.y) * 0x85ebca6bu;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h ^= h >> 15;
    float2 g = float2(h & 65535u, h >> 16) * (2.0 / 65535.0) - 1.0;
    float m = max(0.0, 0.5 - dot(offset, offset));
    float height = dot(g, offset);
    return (m * m * m) * float3(m * g - 8.0 * height * offset, m * height);
}

float3 wave_field(float2 p)
{
    const float skew = 0.366025404;
    const float unskew = 0.211324865;
    float2 cell = floor(p + (p.x + p.y) * skew);
    float2 d = p - cell + (cell.x + cell.y) * unskew;
    int2 step = d.x > d.y ? int2(1, 0) : int2(0, 1);
    int2 i = int2(cell);
    return 46.0 * (wave_corner(i, d) +
                   wave_corner(i + step, d - float2(step) + unskew) +
                   wave_corner(i + 1, d - 1.0 + 2.0 * unskew));
}

// Each crest bends with the slower swell underneath it. Combine travelling
// waves across the wind with a shorter crossing train for the capillary ripples.
float3 wavelets(float2 q, float t, float2 detail, float3 swell)
{
    float2 p = q + 0.062 * swell.xy + swell.z * float2(0.45, -0.32);
    float3 phase = p.x * float3(9.3, 13.8, -6.7) + p.y * float3(2.4, -4.5, 7.1);
    float3 a = sin(phase - t * float3(0.71, 0.96, -0.51));
    float2 r = p + 0.029 * a.xy;
    float2 b = sin(float2(dot(r, float2(28.2, 14.5)), dot(r, float2(17.3, -31.4))) -
                   t * float2(1.34, 1.62));
    float2 chop = float2(a.x + 0.73 * a.y - 0.43 * a.z, 0.26 * a.x - 0.24 * a.y + 0.46 * a.z);
    float2 fine = float2(b.x + 0.48 * b.y, 0.51 * b.x - 0.87 * b.y);
    return float3(0.222 * detail.x * chop + 0.121 * detail.y * fine,
                  0.16 * (a.x + a.y) * detail.x + 0.10 * b.y * detail.y);
}

float3 moving_water(float2 p, float2 velocity, float t, float2 detail = float2(1))
{
    float2 q = float2(dot(p, float2(0.94, -0.342)), dot(p, float2(0.342, 0.94)));
    float2 current = float2(dot(velocity, float2(0.94, -0.342)), dot(velocity, float2(0.342, 0.94)));
    // Wind drives broader waves and patches of rough water, independent
    // of the current. Shorter ripples follow the local flow.
    float3 swell = wave_field(q * float2(0.49, 0.29) - t * float2(0.067, 0.013));
    float gust = sin(dot(q, float2(0.36, 0.15)) - t * 0.074)
               + sin(dot(q, float2(-0.13, 0.27)) + t * 0.047)
               + 0.66 * sin(dot(q, float2(0.14, -0.59)) - t * 0.032);
    float wind = lerp(0.36, 1.48, smoothstep(-1.84, 1.67, gust))
               + 0.38 * smoothstep(0.08, 1.4, length(velocity));
    // Crossfade short advection intervals so neighbouring currents can turn
    // without stretching the pattern over time.
    float phase = frac(t * 0.5);
    float3 a = wavelets(q - current * (2 * phase - 1), t, detail, swell);
    float3 b = wavelets(q - current * (2 * frac(phase + 0.5) - 1), t, detail, swell);
    float3 ripples = lerp(b, a, 1 - smoothstep(0, 1, abs(2 * phase - 1)));
    float2 slope = swell.xy * float2(0.135, 0.080) + wind * ripples.xy;
    float2 normal = slope.x * float2(0.94, -0.342) + slope.y * float2(0.342, 0.94);
    return float3(normal, 0.5 + 0.4 * swell.z + ripples.z);
}

// Project neighbouring sun rays through the same perturbed interface as the
// camera. The Jacobian of this map measures compression of a light footprint.
float2 sun_footprint(float2 p, float3 sun, float depth, float time, float2 flow, float strength)
{
    // Approximate the growing penumbra below the surface by filtering out
    // short wavelengths before differentiating the refracted light footprint.
    float2 detail = 1 / (1 + depth * depth * float2(0.19, 1.1));
    float2 wave = moving_water(p, flow, time, detail).xy * (ripple_slope * strength);
    float3 ray = refract(-sun, normalize(float3(wave.x, 1, wave.y)), 1.0 / 1.333);
    return p + ray.xz * (depth / max(-ray.y, 0.15));
}

float bed_focus(float3 hit, float3 sun, float depth, float time, float2 flow, float waves, float intensity)
{
    if (intensity <= 0 || waves <= 0 || depth <= 0.02 || depth >= 5.5 || sun.y <= 0)
        return 1;
    float3 flat = refract(-sun, float3(0, 1, 0), 1.0 / 1.333);
    float2 p = hit.xz - flat.xz * depth / max(-flat.y, 0.15);
    float step = 0.035;
    float2 rays[3];
    [loop]
    for (int i = 0; i < 3; ++i) {
        float2 sample = p + float2(i & 1, i >> 1) * step;
        rays[i] = sun_footprint(sample, sun, depth, time, flow, waves);
    }
    float2 x = rays[1] - rays[0];
    float2 z = rays[2] - rays[0];
    float compression = step * step / max(abs(x.x * z.y - x.y * z.x), step * step * 0.25);
    float weight = smoothstep(0.02, 0.24, depth) * (1 - smoothstep(0.85, 5.5, depth));
    return max(0.0, 1 + intensity * clamp(compression - 1, -0.32, 1.8) * weight * saturate(sun.y * 2));
}
