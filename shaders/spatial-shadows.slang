import pass_data;
import octahedral;
import shadow_values;
import frame_uniforms;

[shader("vertex")]
float4 spatialVert(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}

[shader("fragment")]
uint4 spatialFrag(float4 position : SV_Position) : SV_Target0
{
    ConstantBuffer<LightsData> lighting = ResourceDescriptorHeap[pass_data.lights];
    Texture2D<uint4> resolved_visibility = ResourceDescriptorHeap[pass_data.resolved_visibility];
    Texture2D<float4> current_surface = ResourceDescriptorHeap[pass_data.current_surface];

    int2 pixel = int2(position.xy);
    uint4 center = resolved_visibility.Load(int3(pixel, 0));
    float4 surface = current_surface.Load(int3(pixel, 0));
    float footprint = max(length(ddx(surface.xyz)), length(ddy(surface.xyz)));
    uint surface_id = center.z >> 16;
    if (surface_id == 0)
        return center;

    uint light_count = lighting.shadow_count;
    uint3 area_mask = 0;
    for (uint i = 0; i < light_count; ++i)
        if (lighting.lights[i].type == 3 && lighting.lights[i].radius > 0.0)
            area_mask[i / 4u] |= 255u << ((i % 4u) * 8u);
    if (!any(area_mask))
        return center;

    // Identical visibility stays constant under any normalized bilateral weights.
    uint width, height;
    resolved_visibility.GetDimensions(width, height);
    uint3 differences = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
        [unroll]
        for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0)
                continue;
            int2 p = clamp(pixel + int2(x, y), int2(0), int2(width, height) - 1);
            uint4 neighbor = resolved_visibility.Load(int3(p, 0));
            if ((neighbor.z >> 16) == surface_id)
                differences |= neighbor.xyz ^ center.xyz;
        }
    differences &= area_mask;
    if (!any(differences))
        return center;

    float3 normal = unpack_normal(surface.w);
    float plane_sigma = max(0.002, min(footprint, 0.5) * 0.1);
    // A constant channel is invariant under normalized filtering. Accumulate
    // only changing area lights, keeping each sum and weight in scalars.
    uint4 output = center;
    for (uint i = 0; i < light_count; ++i) {
        if (((differences[i / 4u] >> ((i % 4u) * 8u)) & 255u) == 0)
            continue;
        float current = unpack_visibility(center, i);
        float sum = current;
        float total = 1.0;
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x) {
                if (x == 0 && y == 0)
                    continue;
                int2 neighbor_pixel = pixel + int2(x, y);
                if (any(neighbor_pixel < 0) || any(neighbor_pixel >= int2(width, height)))
                    continue;
                uint4 neighbor = resolved_visibility.Load(int3(neighbor_pixel, 0));
                if ((neighbor.z >> 16) != surface_id)
                    continue;
                float4 neighbor_surface = current_surface.Load(int3(neighbor_pixel, 0));
                float3 neighbor_normal = unpack_normal(neighbor_surface.w);
                float agreement = dot(normal, neighbor_normal);
                if (agreement < 0.95)
                    continue;
                float3 delta = neighbor_surface.xyz - surface.xyz;
                // Symmetric tangent-plane distance preserves slopes without mixing
                // parallel surfaces at different depths or faces meeting at corners.
                float plane_distance = max(abs(dot(delta, normal)), abs(dot(delta, neighbor_normal)));
                if (plane_distance > 3.0 * plane_sigma ||
                    length(delta) > max(0.01, footprint) * (length(float2(x, y)) + 1.0) * 2.0)
                    continue;
                float geometry_weight = exp(-float(x*x + y*y) / 4.0) * pow(max(agreement, 0.0), 32.0) *
                                        exp(-plane_distance / plane_sigma);
                float value = unpack_visibility(neighbor, i);
                // Trust contrast only after both histories have accumulated:
                // raw binary samples must not be mistaken for shadow edges.
                float confidence = saturate((float(min(center.w, neighbor.w)) - 1.0) / 15.0);
                float sigma = lerp(1.0, 0.1, confidence);
                float difference = value - current;
                float weight = geometry_weight * exp(-difference * difference / (2.0 * sigma * sigma));
                sum += weight * value;
                total += weight;
            }
        pack_visibility(output, i, sum / total);
    }
    return output;
}
