// NBA (render/upscale.h): a player's pixels' motion, where the depth test (the scene's own depth, read only) found the
// player is what the view shows. As motion_vectors_ps: where the point was minus where it is, in UV (x right, y down).
struct Input
{
    float4 position : SV_Position;
    float4 current : TEXCOORD0;
    float4 previous : TEXCOORD1;
};

float4 main(Input input) : SV_Target0
{
    const float2 here = input.current.xy / input.current.w;
    const float2 before = input.previous.xy / max(abs(input.previous.w), 1e-7) * sign(input.previous.w);
    return float4((before - here) * float2(0.5, -0.5), 0.0, 0.0);
}
