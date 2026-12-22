// NBA (render/upscale.h): the main view's camera motion vectors, from its depth. Each pixel's position (its NDC, its
// stored depth, 1) times D R is where the point was: D takes the stored depth back to z/w (the viewport maps z/w to
// min + (max - min) z/w), R = inverse(this frame's kViewProjMatrix) x the previous frame's; the vector is that minus here, in UV (x right, y down), as the upscalers take it; target 1 gets the depth. param0 != 0: |vector| x param0
// as a colour instead (a check of the pass).
struct MotionPush
{
    float2 scale;
    float2 translate;
    uint textureIndex;
    uint samplerIndex;
    float param0;
    float param1;
    float4 r0;
    float4 r1;
    float4 r2;
    float4 r3;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<MotionPush> g_Push;
#else
ConstantBuffer<MotionPush> g_Push : register(b0, space2);
#endif

Texture2D<float4> g_Textures[] : register(t0, space0);

struct Output
{
    float4 motion : SV_Target0;
    float4 depth : SV_Target1;  // the depth again, R32F (FSR reads no depth/stencil image)
};

Output main(float4 position : SV_Position, float2 uv : TEXCOORD0)
{
    Output o;
    const float depth = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(int3(int2(position.xy), 0)).x;
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 previous = ndc.x * g_Push.r0 + ndc.y * g_Push.r1 + depth * g_Push.r2 + g_Push.r3;
    float2 motion = 0.0;
    if (abs(previous.w) > 1e-7)
        motion = (previous.xy / previous.w - ndc) * float2(0.5, -0.5);
    o.depth = float4(depth, 0.0, 0.0, 0.0);
    if (g_Push.param0 != 0.0)
        o.motion = float4(saturate(abs(motion) * g_Push.param0), 0.0, 0.0);  // alpha 0: the composite reads it
    else
        o.motion = float4(motion, 0.0, 0.0);
    return o;
}
