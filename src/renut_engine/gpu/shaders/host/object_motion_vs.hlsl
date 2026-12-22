// NBA (render/upscale.h, per-object motion vectors): a player's geometry again, from the world positions the
// skinning pre-pass exported this frame and the previous one, each through its frame's view-projection (the rows of
// kViewProjMatrix, as player_vso applies them: clip = x r0 + y r1 + z r2 + r3).
struct ObjectMotionPush
{
    float4 current[4];
    float4 previous[4];
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<ObjectMotionPush> g_Push;
#else
ConstantBuffer<ObjectMotionPush> g_Push : register(b0, space2);
#endif

struct Output
{
    float4 position : SV_Position;
    float4 current : TEXCOORD0;
    float4 previous : TEXCOORD1;
};

Output main([[vk::location(0)]] float3 current : POSITION0, [[vk::location(1)]] float3 previous : TEXCOORD0)
{
    Output o;
    o.current = current.x * g_Push.current[0] + current.y * g_Push.current[1] + current.z * g_Push.current[2] +
                g_Push.current[3];
    o.previous = previous.x * g_Push.previous[0] + previous.y * g_Push.previous[1] + previous.z * g_Push.previous[2] +
                 g_Push.previous[3];
    o.position = o.current;
    return o;
}
