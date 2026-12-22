// NBA (render/upscale.h, DESANVK_MV_SHOW=2): the motion vectors the upscaler gets (the camera's and the players' over
// them) drawn as colour, |vector| x 40 in red and green. A check of the passes; alpha 0, as the composite reads it.
#include "utility.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    const float2 motion = SampleBindless(g_Push.textureIndex, g_Push.samplerIndex, input.uv).xy;
    return float4(saturate(abs(motion) * 40.0), 0.0, 0.0);
}
