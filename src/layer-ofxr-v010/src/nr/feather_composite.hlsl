// The feather composite: one fullscreen triangle, three pixel-shader reads and a render-target
// write. See feather_composite.h for why it is a draw and not a compute dispatch.
//
// The draw covers the WHOLE eye now, not only the crop: outside the crop the picture is the
// application's own, and that is exactly where the brightness step against the network's answer is
// visible. `outerGain` lifts it there (1.05 = five percent brighter), which is what makes the
// periphery match the processed centre instead of reading as a darker border.
//
// Inside the crop the three textures are read: the answer, the picture before the network ran, and
// the mask whose R says how much of the answer to keep. Outside it there is nothing to blend, so
// the sample is the original times the gain - no second read of the answer, whose extent ends at
// the crop's border.

// Three vertices covering the viewport: (-1,-1) (3,-1) (-1,3).
float4 vs_main(uint id : SV_VertexID) : SV_POSITION
{
    float2 p = float2((id << 1) & 2, id & 2);   // (0,0) (2,0) (0,2)
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

Texture2D<float4> Answer : register(t0);   // the network's answer, copied out of the eye
Texture2D<float4> Before : register(t1);   // the picture before the network ran
Texture2D<float4> Mask : register(t2);     // R = how much of the answer to keep

// cropOrigin: the crop's top-left in the eye, in pixels. cropSize: its extent, in pixels.
// eyeOrigin / eyeSize: the eye's rectangle in the target, so a pixel can be mapped to the crop.
// outerGain: what the picture outside the crop is multiplied by.
cbuffer Push : register(b0)
{
    float2 cropOrigin;
    float2 cropSize;
    float2 eyeOrigin;
    float2 outerGain;
};

float4 ps_main(float4 pos : SV_POSITION) : SV_TARGET
{
    // pos.xy is the pixel centre in the target's texels; the viewport starts at the eye's origin.
    const int2 eyePixel = int2(pos.xy - eyeOrigin);
    const int2 cropPixel = eyePixel - int2(cropOrigin);

    const float4 before = Before.Load(int3(eyePixel, 0));

    // Outside the crop: the application's own picture, lifted. The answer and the mask do not
    // exist here, so they are not sampled.
    if (cropPixel.x < 0 || cropPixel.y < 0 ||
        cropPixel.x >= int(cropSize.x) || cropPixel.y >= int(cropSize.y)) {
        return float4(saturate(before.rgb * outerGain.x), before.a);
    }

    // The answer texture is the eye's size and holds the crop where the crop was: read it at the
    // eye's own coordinate, not the crop-relative one.
    const float4 answer = Answer.Load(int3(eyePixel, 0));
    const float weight = saturate(Mask.Load(int3(cropPixel, 0)).r);

    return lerp(before, answer, weight);
}
