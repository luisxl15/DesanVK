// NBA (render/upscale.h, renut_upscale_fxaa): upscaled_compose_ps with FXAA over the temporal upscaler's colour, like
// PC games that keep a post-process antialiasing next to DLSS/FSR. The colour comes from the upscaler (slot in param1,
// of the destination's size), the alpha from the main view (the game's final composite reads the scene's alpha).
#include "utility.hlsli"
#include "fxaa.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    const float alpha = SampleBindless(g_Push.textureIndex, g_Push.samplerIndex, input.uv).a;
    const float3 colour = Fxaa(g_Textures[NonUniformResourceIndex(asuint(g_Push.param1))],
                               g_Samplers[NonUniformResourceIndex(g_Push.samplerIndex)], input.uv / g_Push.scale).rgb;
    return float4(colour, alpha);
}
