// Octahedral directions use signed coordinates in [-1, 1] on both axes.
float2 sign_not_zero(float2 v)
{
    return float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

float2 oct_encode(float3 direction)
{
    direction /= max(abs(direction.x) + abs(direction.y) + abs(direction.z), 1e-8);
    float2 p = direction.xy;
    if (direction.z < 0.0)
        p = (1.0 - abs(p.yx)) * sign_not_zero(p);
    return p;
}

float3 oct_decode(float2 p)
{
    float3 n = float3(p, 1.0 - abs(p.x) - abs(p.y));
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * sign_not_zero(n.xy);
    return normalize(n);
}

// Two 12-bit coordinates form an exactly representable nonnegative float.
float pack_normal(float3 normal)
{
    uint2 encoded = uint2(round(saturate(oct_encode(normal) * 0.5 + 0.5) * 4095.0));
    return float(encoded.x | (encoded.y << 12));
}

float3 unpack_normal(float value)
{
    uint encoded = uint(value);
    return oct_decode(float2(encoded & 4095u, encoded >> 12) / 4095.0 * 2.0 - 1.0);
}
