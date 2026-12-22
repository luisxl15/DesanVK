// NBA (render/upscale.h, renut_antialiasing=fxaa): the main 3D view resolved with antialiasing by luminance edges, in
// one pass. Each pixel on an edge finds the edge's direction (the larger of the horizontal and vertical second
// differences), walks along it both ways to its ends, and samples across it by how far it sits from the nearer end;
// small isolated details get a blend from their neighbourhood instead. The scene's alpha is kept as it was (the
// game's final composite reads it).
#include "utility.hlsli"
#include "fxaa.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    return Fxaa(g_Textures[NonUniformResourceIndex(g_Push.textureIndex)],
                g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)], input.uv);
}
