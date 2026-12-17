#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Reconstructed luma is a separate 2D texture. Chroma and original
// texture dimensions come from the existing decoder views.
inline constexpr char kTinyNeuralPresent[] = R"HLSL(
Texture2D<float> neuralLuma : register(t0);
#ifdef UPSCALE_ARRAY_VIEW
Texture2DArray<float2> originalChroma : register(t1);
Texture2DArray<float> originalLuma : register(t2);
#else
Texture2D<float2> originalChroma : register(t1);
Texture2D<float> originalLuma : register(t2);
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
float4 main(ShaderInput input) : SV_TARGET {
    uint w,h;
#ifdef UPSCALE_ARRAY_VIEW
    uint slices;
    originalLuma.GetDimensions(w,h,slices);
#else
    originalLuma.GetDimensions(w,h);
#endif
    float2 activeUV = saturate(input.tex * float2(w,h) / max(activeLumaSize,float2(1,1)));
    float y = neuralLuma.Sample(theSampler,activeUV);
    float2 coord = min(input.tex + chromaOffset, chromaTexMax);
#ifdef UPSCALE_ARRAY_VIEW
    float2 uv = originalChroma.Sample(theSampler,float3(coord,0));
#else
    float2 uv = originalChroma.Sample(theSampler,coord);
#endif
    return float4(mul(float3(y,uv)-offsets,cscMatrix),1);
}
)HLSL";
