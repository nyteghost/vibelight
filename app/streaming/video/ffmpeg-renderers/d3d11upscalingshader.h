#pragma once

// Original separable cubic luma reconstruction, fused with the existing CSC.
// The shader uses integer texel loads clamped to active video dimensions,
// including padded decoder surfaces. No intermediate render target is needed.
static constexpr char kD3D11UpscalingShader[] = R"HLSL(
#ifdef UPSCALE_ARRAY_VIEW
Texture2DArray<float> luminancePlane : register(t0);
Texture2DArray<float2> chrominancePlane : register(t1);
#else
Texture2D<float> luminancePlane : register(t0);
Texture2D<float2> chrominancePlane : register(t1);
#endif
SamplerState theSampler : register(s0);
struct ShaderInput { float4 pos : SV_POSITION; float2 tex : TEXCOORD0; };
cbuffer CSC_CONST_BUF : register(b0) {
    float3x3 cscMatrix;
    float3 offsets;
    float2 chromaOffset;
    float2 chromaTexMax;
    float2 activeLumaSize;
    float cubicCoefficient;
    float upscalePadding;
};
float cubic(float x) {
    x = abs(x);
    float a = cubicCoefficient;
    if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1.0;
    if (x < 2.0) return ((a * x - 5.0 * a) * x + 8.0 * a) * x - 4.0 * a;
    return 0.0;
}
float4 main(ShaderInput input) : SV_TARGET {
    uint width, height;
#ifdef UPSCALE_ARRAY_VIEW
    uint slices;
    luminancePlane.GetDimensions(width, height, slices);
#else
    luminancePlane.GetDimensions(width, height);
#endif
    float2 pixel = input.tex * float2(width, height) - 0.5;
    int2 base = int2(floor(pixel));
    float2 f = frac(pixel);
    int2 last = max(int2(0, 0), min(int2(activeLumaSize), int2(width, height)) - 1);
    // Precompute separable weights instead of recalculating both at each tap.
    float4 wx = float4(cubic(-1.0 - f.x), cubic(-f.x), cubic(1.0 - f.x), cubic(2.0 - f.x));
    float4 wy = float4(cubic(-1.0 - f.y), cubic(-f.y), cubic(1.0 - f.y), cubic(2.0 - f.y));
    float y = 0.0;
    float low = 1.0, high = 0.0;
    [unroll] for (int j = -1; j <= 2; ++j) {
        [unroll] for (int i = -1; i <= 2; ++i) {
            int2 coord = clamp(base + int2(i,j), int2(0,0), last);
#ifdef UPSCALE_ARRAY_VIEW
            float sampleY = luminancePlane.Load(int4(coord, 0, 0));
#else
            float sampleY = luminancePlane.Load(int3(coord, 0));
#endif
            y += sampleY * wx[i + 1] * wy[j + 1];
            if (i >= 0 && i <= 1 && j >= 0 && j <= 1) {
                low = min(low, sampleY);
                high = max(high, sampleY);
            }
        }
    }
    float2 chromaCoord = min(input.tex + chromaOffset, chromaTexMax);
#ifdef UPSCALE_ARRAY_VIEW
    float2 uv = chrominancePlane.Sample(theSampler, float3(chromaCoord, 0));
#else
    float2 uv = chrominancePlane.Sample(theSampler, chromaCoord);
#endif
    float3 yuv = float3(clamp(y, low, high), uv) - offsets;
    return float4(mul(yuv, cscMatrix), 1.0);
}
)HLSL";
