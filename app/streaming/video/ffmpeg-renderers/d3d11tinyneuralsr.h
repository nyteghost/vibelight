#pragma once
// Standalone D3D11 proof of concept. Not wired to live video.
inline constexpr char kTinyLumaCompute[] = R"HLSL(
#ifdef VIDEO_ARRAY
Texture2DArray<float> sourceLuma : register(t0);
#else
Texture2D<float> sourceLuma : register(t0);
#endif
#ifdef VIDEO_INPUT
cbuffer VideoInput : register(b0) {
    uint2 activeSize;
    float rangeOffset;
    float rangeScale;
};
#endif
StructuredBuffer<float> weights : register(t1);
RWTexture2D<float> outputLuma : register(u0);
float loadLuma(int2 p) {
#ifdef VIDEO_ARRAY
    float y = sourceLuma.Load(int4(p,0,0));
#else
    float y = sourceLuma.Load(int3(p,0));
#endif
#ifdef VIDEO_INPUT
    return saturate((y - rangeOffset) / rangeScale);
#else
    return y;
#endif
}
[numthreads(8,8,1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint w,h;
#ifdef VIDEO_ARRAY
    uint slices;
    sourceLuma.GetDimensions(w,h,slices);
#else
    sourceLuma.GetDimensions(w,h);
#endif
#ifdef VIDEO_INPUT
    w = min(w, activeSize.x);
    h = min(h, activeSize.y);
#endif
    if (tid.x >= w || tid.y >= h) return;
    int2 p = int2(tid.xy), last = int2(w,h)-1;
    float center = loadLuma(p);
    float x[9];
    [unroll] for(int j=0;j<3;j++) {
        [unroll] for(int i=0;i<3;i++)
            x[j*3+i] = loadLuma(clamp(p+int2(i-1,j-1),int2(0,0),last))-center;
    }
    float hidden[8];
    [unroll] for(int j=0;j<8;j++){
        float z=weights[j*10+9];
        [unroll] for(int i=0;i<9;i++) z+=weights[j*10+i]*x[i];
        hidden[j]=max(0.0,z);
    }
    [unroll] for(int phase=0;phase<4;phase++){
        float y=center+weights[80+phase*9+8];
        [unroll] for(int j=0;j<8;j++) y+=weights[80+phase*9+j]*hidden[j];
#ifdef VIDEO_INPUT
        outputLuma[tid.xy*2+uint2(phase%2,phase/2)]=rangeOffset+rangeScale*saturate(y);
#else
        outputLuma[tid.xy*2+uint2(phase%2,phase/2)]=saturate(y);
#endif
    }
}
)HLSL";
