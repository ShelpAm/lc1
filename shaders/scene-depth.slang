float nearest_depth(Texture2DMS<float> scene_depth, int2 pixel, uint sample_count)
{
    float depth = 1.0;
    for (uint i = 0; i < max(sample_count, 1u); ++i)
        depth = min(depth, scene_depth.Load(pixel, int(i)));
    return depth;
}
