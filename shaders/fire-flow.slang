#include "fire-common.slang"

struct FireLog {
    float4 center_radius;
    float4 axis_half_length;
};

struct FlowInputs {
    float4 *flow;
    float4 *temporary;
    float *pressure;
    float *divergence;
    Spark *sparks;
    float time;
    float dt;
    float wind;
    int mode;
    uint frame;
    float wind_z;
    FireLog *logs;
};
[[vk::push_constant]] ConstantBuffer<FlowInputs> sim;

float3 curl(float4 *field, int i)
{
    float3 x = field[i + 1].xyz - field[i - 1].xyz;
    float3 y = field[i + stride_y].xyz - field[i - stride_y].xyz;
    float3 z = field[i + stride_z].xyz - field[i - stride_z].xyz;
    return float3(y.z - z.y, z.x - x.z, x.y - y.x);
}

float3 gradient(float *field, int i)
{
    return float3(field[i + 1] - field[i - 1],
                  field[i + stride_y] - field[i - stride_y],
                  field[i + stride_z] - field[i - stride_z]);
}

float4 advect(int3 cell, int i, bool edge, float2 wind)
{
    float3 p = grid_origin + cell_size * cell;
    float3 back = cell - sim.flow[i].xyz * (sim.dt / cell_size);
    float4 previous = sample_flow(sim.flow, back);
    float heat = max(0.0, previous.w - sim.dt * (1.39 + 1.48 * previous.w));
    float3 velocity = previous.xyz * exp(-0.67 * sim.dt);

    float distance = length(p.xz);
    float3 draft = float3(1.2 * wind - 0.64 * p.xz, 0.14).xzy;
    velocity += sim.dt * lerp(1.7, 0.71, previous.w) * (draft - velocity);
    velocity.y += sim.dt * (6.8 * heat + 0.32 * (1.0 - smoothstep(0.14, 0.55, distance)) * exp(-p.y));
    velocity.xz += sim.dt * wind * (2.0 + 0.75 * heat);

    // The same local axes and dimensions place the logs and feed the flame.
    if (p.y < 0.4 && distance < 0.36) {
        float surface = 1.0;
        [unroll]
        for (int j = 0; j < 6; ++j) {
            FireLog log = sim.logs[j];
            float3 delta = p - log.center_radius.xyz;
            float3 axis = log.axis_half_length.xyz;
            float extent = log.axis_half_length.w;
            float along = clamp(dot(delta, axis), -extent, extent);
            surface = min(surface, length(delta - axis * along) - log.center_radius.w);
        }
        float3 q = p * 12.0 + sim.time * float3(1.47, -3.64, 0.63);
        float3 drift = float3(noise3(q + 55), noise3(q * 0.79), noise3(q - 93)) - 0.5;
        float fuel = 0.718 + 1.71 * drift.y + 1.03 * (noise3(q * 1.7 + 0.29 * sim.time) - 0.5)
                   + 0.12 * sin(sim.time * 15 + 18 * p.z);
        float wood = (1.0 - smoothstep(0.055, 0.335, distance)) *
                     (1.0 - smoothstep(0.002, 0.037, abs(surface - 0.005)));
        float coals = 0.5 * (1.0 - smoothstep(0.09, 0.24, distance)) *
                      (1.0 - smoothstep(0.032, 0.081, p.y));
        float source = max(wood, coals);
        float outside = smoothstep(-0.025, -0.007, surface);
        heat = max(heat, source * clamp(fuel, 0.16, 1.32)) * outside;
        velocity += sim.dt * source * (float3(0, 11, 0) + drift * 34.0);
        velocity *= outside;
    }

    // The last projection left the curl magnitude in divergence scratch.
    if (!edge && (previous.w > 0.001 || p.y < 0.66)) {
        float3 grad = gradient(sim.divergence, i);
        velocity += sim.dt * 24.0 * cross(grad / (length(grad) + 0.003), curl(sim.flow, i));
    }
    if (edge) {
        velocity = lerp(velocity, draft, 0.12);
        heat *= 0.11;
    }
    if (p.y < 0.024)
        velocity.y = max(velocity.y, 0.0);
    return float4(clamp(velocity, -3.0, 3.0), heat);
}

void update_sparks(uint lane, float2 wind)
{
    float gust = saturate(length(wind));
    float rate = 0.32 + 6.4 * gust * gust + 1.03 * pow(saturate(sin(sim.time * 6.9)), 9);
    for (uint i = lane; i < 256; i += 128) {
        Spark spark = sim.sparks[i];
        spark.pos.w = max(0.0, spark.pos.w - sim.dt);
        if (spark.pos.w == 0.0) {
            uint seed = sim.frame * 7553u + i * 9037u;
            if (fire_random(seed) < sim.dt * rate) {
                float angle = fire_random(seed + 1) * 6.2831853;
                float radius = 0.055 + 0.17 * fire_random(seed + 2);
                spark.pos = float4(radius * sin(angle), 0.125 + 0.094 * fire_random(seed + 3),
                                   radius * cos(angle), 0.22 + 1.24 * pow(fire_random(seed + 7), 2));
                // Most embers drift with the gas. A small fraction leave
                // the fuel fast enough to escape the top of the hot column.
                float kick = 3.5 * pow(fire_random(seed + 9), 7);
                spark.vel = float4(0.6 * (fire_random(seed + 4) - 0.5),
                                   0.46 + 1.31 * fire_random(seed + 5) + kick,
                                   0.64 * (fire_random(seed + 6) - 0.5), fire_random(seed + 8));
            }
        } else {
            float3 cell = (spark.pos.xyz - grid_origin) / cell_size;
            float3 air = sample_flow(sim.flow, cell).xyz;
            float3 target = air * (0.6 + 0.35 * spark.vel.w) +
                            float3(1.25 * wind.x, 0.38, 0.09 + 1.25 * wind.y);
            float3 drift = float3(0.41 * sin(8 * sim.time + i), -0.37, 0.44 * cos(11 * sim.time + i));
            spark.vel.xyz += sim.dt * ((target - spark.vel.xyz) * 3.1 + drift);
            spark.pos.xyz += sim.dt * spark.vel.xyz;
        }
        sim.sparks[i] = spark;
    }
}

// One full-grid dispatch per stage, except for the single workgroup of sparks.
[shader("compute")]
[numthreads(8, 4, 4)]
void simulate(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex)
{
    float2 wind = float2(sim.wind, sim.wind_z);
    if (sim.mode == 5) {
        update_sparks(lane, wind);
        return;
    }

    int3 cell = int3(id);
    int i = cell_index(cell);
    bool edge = any(cell == 0) || any(cell == grid_size - 1);
    if (sim.mode == 0) {
        sim.temporary[i] = advect(cell, i, edge, wind);
    } else if (sim.mode == 1) {
        float d = 0.0;
        if (!edge) {
            float4 *v = sim.temporary;
            d = (v[i + 1].x - v[i - 1].x) + (v[i + stride_y].y - v[i - stride_y].y)
              + (v[i + stride_z].z - v[i - stride_z].z);
        }
        sim.divergence[i] = 0.5 * d;
    } else if (sim.mode == 2 || sim.mode == 3) {
        // Jacobi relaxation ping-pongs between the two halves of the pressure buffer.
        int src = sim.mode == 2 ? 0 : cell_count;
        int j = src + i;
        float sum = 0.0;
        if (!edge) {
            float *p = sim.pressure;
            sum = p[j + 1] + p[j - 1] + p[j + stride_y] + p[j - stride_y]
                + p[j + stride_z] + p[j - stride_z];
        }
        sim.pressure[cell_count - src + i] = (sum - sim.divergence[i]) / 6.0;
    } else {
        float4 projected = sim.temporary[i];
        float spin = 0.0;
        if (!edge) {
            projected.xyz -= 0.5 * gradient(sim.pressure, i);
            // Curl of a pressure gradient is zero. Use the read-only velocity
            // field to cache spin without a second dispatch or neighbour races.
            spin = length(curl(sim.temporary, i));
        }
        sim.flow[i] = projected;
        sim.divergence[i] = spin;
    }
}
