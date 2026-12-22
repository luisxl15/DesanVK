// NBA (render/upscale.h): the main 3D view resolved into a destination of another scale. Unlike present_ps it keeps
// every channel: the game keeps data in the scene's alpha, which its final composite reads.
#include "utility.hlsli"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    return SampleBindless(g_Push.textureIndex, g_Push.samplerIndex, input.uv);
}
