// NBA (backend/present.cpp, FrameGenReduced): present_ps for the two frames that frame generation receives at the
// shown size, reading only the texture's level 0. The final frame is the destination of a scaled resolve and has
// smaller levels, already rounded to 8 bits (HostTexture::extra_levels); the copy before the HUD has a single level.
// With the normal selection, reducing by half, one came from level 1 and the other from level 0: one colour step of
// difference in half the pixels, which the generation takes for HUD and leaves still, a dotting over everything that
// moves.
#include "utility.hlsli"

float4 ReduceLevel0(float2 uv)
{
    Texture2D<float4> source = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)];
    SamplerState bilinear = g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)];
    uint width, height;
    source.GetDimensions(width, height);
    // What a shown pixel covers; each bilinear sample takes two texels per axis.
    const float2 area = float2(abs(ddx(uv.x)), abs(ddy(uv.y)));
    const int2 taps = clamp(int2(ceil(area * float2(width, height) * 0.5 - 0.01)), 1, 4);
    float4 sum = 0.0;
    for (int y = 0; y < taps.y; ++y)
    {
        for (int x = 0; x < taps.x; ++x)
            sum += source.SampleLevel(bilinear, uv + area * ((float2(x, y) + 0.5) / float2(taps) - 0.5), 0.0);
    }
    return sum / float(taps.x * taps.y);
}

#define NBA_REDUCE_LEVEL0
#include "present_ps.hlsl"
