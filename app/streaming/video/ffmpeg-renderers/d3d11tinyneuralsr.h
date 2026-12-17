#pragma once
// Standalone D3D11 proof of concept. Not wired to live video.
inline constexpr char kTinyLumaCompute[] = R"HLSL(
Texture2D<float> sourceLuma : register(t0);
StructuredBuffer<float> weights : register(t1);
RWTexture2D<float> outputLuma : register(u0);
[numthreads(8,8,1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint w,h;
    sourceLuma.GetDimensions(w,h);
    if (tid.x >= w || tid.y >= h) return;
    int2 p = int2(tid.xy), last = int2(w,h)-1;
    float center = sourceLuma.Load(int3(p,0));
    float x[9];
    [unroll] for(int j=0;j<3;j++) {
        [unroll] for(int i=0;i<3;i++)
            x[j*3+i] = sourceLuma.Load(int3(clamp(p+int2(i-1,j-1),int2(0,0),last),0))-center;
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
        outputLuma[tid.xy*2+uint2(phase%2,phase/2)]=saturate(y);
    }
}
)HLSL";
