// NBA (render/upscale.h): the full-screen triangle of SMAA's blend (smaa_resolve_ps). Like present_vs, but without its
// constants: SMAA's layout (thirdparty/SMAA-ACE) has no UtilityPush.
struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
    VSOutput output;
    const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = uv;
    return output;
}
