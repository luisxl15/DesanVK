// NBA (render/upscale.h, renut_antialiasing=smaa and renut_upscale_aa=smaa): SMAA's last pass, the neighbourhood blend
// of the SMAA.hlsl library (thirdparty/SMAA-ACE), written into the scene resolve's destination. The same as its
// SMAAResolvePS, but the alpha comes from the main view (SceneAlpha): the game's final composite reads the scene's
// alpha, and the upscalers' output only has the colour. The same descriptor set as the compute passes, plus SceneAlpha
// and a push constant with the scale of its coordinates.
#define SMAA_ENABLE_PIXEL 0
#define SMAA_ENABLE_COMPUTE 0
#include "SMAA.hlsl"

struct NbaSmaaPush
{
    float2 alphaScale;  // screen coordinates -> the main view's
    float2 pad;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<NbaSmaaPush> g_Nba;
#else
ConstantBuffer<NbaSmaaPush> g_Nba : register(b1);
#endif

[[vk::binding(14, 0)]] Texture2D<float4> SceneAlpha : register(t7);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    const float2 texcoord = input.position.xy * ScreenParams.zw;
    const int2 pixel = int2(input.position.xy);
    const float3 colour = SMAANeighborhoodBlendingPS(texcoord, pixel, ColorTexLinear, BlendTex).rgb;
    const float alpha = SceneAlpha.SampleLevel(ColorLinearSampler, texcoord * g_Nba.alphaScale, 0).a;
    return float4(colour, alpha);
}
