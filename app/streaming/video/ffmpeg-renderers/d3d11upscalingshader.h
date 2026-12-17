#pragma once

// Original separable cubic luma reconstruction, fused with the existing CSC.
// The shader uses integer texel loads clamped to active video dimensions,
// including padded decoder surfaces. No intermediate render target is needed.
static constexpr char kD3D11UpscalingShader[] = R"HLSL(
Texture2D<float> luminancePlane : register(t0);
Texture2D<float2> chrominancePlane : register(t1);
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
    luminancePlane.GetDimensions(width, height);
    float2 pixel = input.tex * float2(width, height) - 0.5;
    int2 base = int2(floor(pixel));
    float2 f = frac(pixel);
    int2 last = max(int2(0, 0), int2(activeLumaSize) - 1);
    float y = 0.0;
    float low = 1.0, high = 0.0;
    [unroll] for (int j = -1; j <= 2; ++j) {
        [unroll] for (int i = -1; i <= 2; ++i) {
            float sampleY = luminancePlane.Load(int3(clamp(base + int2(i,j), int2(0,0), last), 0));
            y += sampleY * cubic(float(i) - f.x) * cubic(float(j) - f.y);
            if (i >= 0 && i <= 1 && j >= 0 && j <= 1) {
                low = min(low, sampleY);
                high = max(high, sampleY);
            }
        }
    }
    float2 uv = chrominancePlane.Sample(theSampler, min(input.tex + chromaOffset, chromaTexMax));
    float3 yuv = float3(clamp(y, low, high), uv) - offsets;
    return float4(mul(yuv, cscMatrix), 1.0);
}
)HLSL";
