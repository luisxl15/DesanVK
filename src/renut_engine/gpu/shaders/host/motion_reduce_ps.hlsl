// NBA (render/frame_gen.h): the vectors and the depth at the size the frame generation works at. FSR's generation
// takes a render size no larger than its display size (its pyramid that fills the holes of the vector field is half
// the display's and is walked at the render's). By point: two objects' vectors, or depths, have no average.
#include "utility.hlsli"

struct Output
{
    float4 motion : SV_Target0;  // UV: the same at any size
    float4 depth : SV_Target1;
};

Output main(float4 position : SV_Position)
{
    const int3 at = int3(int2(position.xy * g_Push.scale), 0);
    Output o;
    o.motion = float4(g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(at).xy, 0.0, 0.0);
    o.depth = float4(g_Textures[NonUniformResourceIndex(asuint(g_Push.param0))].Load(at).x, 0.0, 0.0, 0.0);
    return o;
}
