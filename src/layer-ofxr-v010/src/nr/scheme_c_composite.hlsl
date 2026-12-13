// Scheme C's one stage: a general rescale. The composite is a plain copy, so it needs no shader.
//
// The scheme, per eye
// -------------------
//   1. crop the centre square out of the eye                  - a 1:1 texture copy
//   2. run the network on that crop, at the crop's own size
//   3. shrink the whole eye to the network's extent           - ps_scale, downwards
//   4. run the network on that shrink
//   5. enlarge the reduced answer back over the eye           - ps_scale, upwards
//   6. put the sharp answer over the centre                   - a 1:1 texture copy
//
// Only step 5's enlargement needs a filter, and one bilinear tap is the right one either way: the
// shrink averages a neighbourhood (which is what a shrink is), the enlargement interpolates
// (which is what it is for). The two directions differ only in which way the sample rect and the
// viewport compare.
//
// The draw is a draw and not a compute dispatch because the eye is B8G8R8A8 and D3D12 gives that
// format no UAV. A render target it does support.

// Three vertices covering the viewport: (-1,-1) (3,-1) (-1,3).
float4 vs_main(uint id : SV_VertexID) : SV_POSITION
{
    float2 p = float2((id << 1) & 2, id & 2);   // (0,0) (2,0) (0,2)
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

Texture2D<float4> Source : register(t0);
SamplerState LinearSampler : register(s0);

// srcOrigin: the region's top-left in Source, in pixels.
// srcSize:   the region's extent in Source, in pixels.
// srcTexSize: Source's own size, for turning that into normalised coordinates.
// dstSize:   the target's extent, in pixels (also the viewport).
cbuffer Push : register(b0)
{
    float2 srcOrigin;
    float2 srcSize;
    float2 srcTexSize;
    float2 dstSize;
};

float4 ps_scale(float4 pos : SV_POSITION) : SV_TARGET
{
    const float2 uv = (srcOrigin + pos.xy / dstSize * srcSize) / srcTexSize;
    return Source.SampleLevel(LinearSampler, uv, 0);
}
