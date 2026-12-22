// NBA (render/upscale.h): FXAA, the antialiasing pass by luminance edges (fxaa_ps at the view's resolve,
// upscaled_compose_fxaa_ps over the temporal upscaler's output). Every pixel on an edge finds its direction (the
// larger of the horizontal and vertical second differences), walks along it to its ends and samples across it by the
// distance to the nearer end; small isolated details get a mix of the neighbourhood. Returns the centre's alpha.
#ifndef NBA_FXAA_HLSLI
#define NBA_FXAA_HLSLI

static const float kEdgeMin = 1.0 / 24.0;     // contrast below this: not an edge
static const float kEdgeRelative = 1.0 / 8.0; // nor below this fraction of the brightest neighbour
static const float kSubpixel = 0.75;          // how much of the neighbourhood blend a lone detail takes
static const int kSteps = 10;
static const float kStepSize[kSteps] = {1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0};

float Luma(float3 c)
{
    return dot(c, float3(0.299, 0.587, 0.114));
}

float4 Fxaa(Texture2D<float4> tex, SamplerState smp, float2 uv)
{
    uint w, h;
    tex.GetDimensions(w, h);
    const float2 px = 1.0 / float2(w, h);

    const float4 centre = tex.SampleLevel(smp, uv, 0);
    const float c = Luma(centre.rgb);
    const float n = Luma(tex.SampleLevel(smp, uv + float2(0, -px.y), 0).rgb);
    const float s = Luma(tex.SampleLevel(smp, uv + float2(0, px.y), 0).rgb);
    const float e = Luma(tex.SampleLevel(smp, uv + float2(px.x, 0), 0).rgb);
    const float wl = Luma(tex.SampleLevel(smp, uv + float2(-px.x, 0), 0).rgb);
    const float lo = min(c, min(min(n, s), min(e, wl)));
    const float hi = max(c, max(max(n, s), max(e, wl)));
    const float range = hi - lo;
    if (range < max(kEdgeMin, hi * kEdgeRelative))
        return centre;

    const float ne = Luma(tex.SampleLevel(smp, uv + float2(px.x, -px.y), 0).rgb);
    const float nw = Luma(tex.SampleLevel(smp, uv + float2(-px.x, -px.y), 0).rgb);
    const float se = Luma(tex.SampleLevel(smp, uv + float2(px.x, px.y), 0).rgb);
    const float sw = Luma(tex.SampleLevel(smp, uv + float2(-px.x, px.y), 0).rgb);

    // An edge along x changes most across y.
    const float across_y = 2.0 * abs(n + s - 2.0 * c) + abs(ne + se - 2.0 * e) + abs(nw + sw - 2.0 * wl);
    const float across_x = 2.0 * abs(e + wl - 2.0 * c) + abs(ne + nw - 2.0 * n) + abs(se + sw - 2.0 * s);
    const bool along_x = across_y >= across_x;

    // The side of the pixel the edge lies on: the neighbour that differs more.
    const float before = along_x ? n : wl, after = along_x ? s : e;
    const float d_before = abs(before - c), d_after = abs(after - c);
    const bool towards_before = d_before >= d_after;
    float step = along_x ? px.y : px.x;
    if (towards_before)
        step = -step;
    const float other = towards_before ? before : after;
    const float edge_luma = 0.5 * (c + other);
    const float threshold = 0.25 * max(d_before, d_after);

    // Walk along the edge, half a pixel over onto it, until the luminance leaves the edge's.
    float2 on_edge = uv;
    if (along_x) on_edge.y += 0.5 * step; else on_edge.x += 0.5 * step;
    const float2 dir = along_x ? float2(px.x, 0) : float2(0, px.y);
    float2 a = on_edge - dir, b = on_edge + dir;
    float end_a = Luma(tex.SampleLevel(smp, a, 0).rgb) - edge_luma;
    float end_b = Luma(tex.SampleLevel(smp, b, 0).rgb) - edge_luma;
    bool done_a = abs(end_a) >= threshold, done_b = abs(end_b) >= threshold;
    [unroll]
    for (int i = 1; i < kSteps && !(done_a && done_b); ++i)
    {
        if (!done_a)
        {
            a -= dir * kStepSize[i];
            end_a = Luma(tex.SampleLevel(smp, a, 0).rgb) - edge_luma;
            done_a = abs(end_a) >= threshold;
        }
        if (!done_b)
        {
            b += dir * kStepSize[i];
            end_b = Luma(tex.SampleLevel(smp, b, 0).rgb) - edge_luma;
            done_b = abs(end_b) >= threshold;
        }
    }
    const float dist_a = along_x ? uv.x - a.x : uv.y - a.y;
    const float dist_b = along_x ? b.x - uv.x : b.y - uv.y;
    const bool nearer_a = dist_a < dist_b;
    const float nearest = min(dist_a, dist_b);
    float offset = 0.5 - nearest / (dist_a + dist_b);
    // Only where the nearer end turns the way the pixel does (else the pixel is not on this side of the step).
    const bool centre_darker = c < edge_luma;
    if (((nearer_a ? end_a : end_b) < 0.0) == centre_darker)
        offset = 0.0;

    // Lone details: by how far the pixel stands from its neighbourhood's average.
    const float average = (2.0 * (n + s + e + wl) + ne + nw + se + sw) / 12.0;
    const float lone = saturate(abs(average - c) / range);
    const float smooth_lone = (-2.0 * lone + 3.0) * lone * lone;
    offset = max(offset, smooth_lone * smooth_lone * kSubpixel);

    float2 sample_uv = uv;
    if (along_x) sample_uv.y += offset * step; else sample_uv.x += offset * step;
    return float4(tex.SampleLevel(smp, sample_uv, 0).rgb, centre.a);
}

#endif
