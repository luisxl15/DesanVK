// NBA (render/upscale.h): an upscaler's output written into the scene's resolve destination. The colour is the
// upscaler's (param1's bits: its bindless slot, the same size as the destination), the alpha the main view's
// (textureIndex, sampled as scaled_resolve_ps does): the game keeps data in the scene's alpha, which its final
// composite reads, and the upscalers keep only the colour.
#include "utility.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    const float alpha = SampleBindless(g_Push.textureIndex, g_Push.samplerIndex, input.uv).a;
    const float3 colour = SampleBindless(asuint(g_Push.param1), g_Push.samplerIndex, input.uv / g_Push.scale).rgb;
    return float4(colour, alpha);
}
