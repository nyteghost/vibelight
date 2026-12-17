#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone luma-only block-motion experiment, not a live frame generator.
inline constexpr char kFrameInterpolationCompute[] = R"HLSL(
Texture2D<float> previousFrame : register(t0);
Texture2D<float> nextFrame : register(t1);
Texture2D<float4> motionIn : register(t2);
RWTexture2D<float4> motionOut : register(u0);
RWTexture2D<float> outputLuma : register(u1);
SamplerState linearClamp : register(s0);
cbuffer Config : register(b0) {
    uint width;
    uint height;
    float phase;
    float pad;
};
float samplePrev(int2 p) {
    return previousFrame.Load(int3(clamp(p,int2(0,0),int2(width,height)-1),0));
}
float sampleNext(int2 p) {
    return nextFrame.Load(int3(clamp(p,int2(0,0),int2(width,height)-1),0));
}
float searchCost(int2 origin,int2 delta,bool reverse) {
    float cost=0.0;
    [loop] for(int j=0;j<8;j+=2) {
        [loop] for(int i=0;i<8;i+=2) {
            int2 p=origin+int2(i,j);
            float a=reverse?sampleNext(p):samplePrev(p);
            float b=reverse?samplePrev(p+delta):sampleNext(p+delta);
            cost+=abs(a-b);
        }
    }
    return cost/16.0;
}
float3 findMotion(int2 origin,bool reverse) {
    float best=searchCost(origin,int2(0,0),reverse);
    float bestRank=best;
    int2 move=int2(0,0);
    [loop] for(int dy=-4;dy<=4;dy++){
        [loop] for(int dx=-4;dx<=4;dx++){
            float err=searchCost(origin,int2(dx,dy),reverse);
            float rank=err+0.0001*float(abs(dx)+abs(dy));
            if(rank<bestRank) {
                bestRank=rank;best=err;move=int2(dx,dy);
            }
        }
    }
    return float3(float2(move),best);
}
[numthreads(8,8,1)]
void estimate(uint3 id:SV_DispatchThreadID) {
    if(id.x>=(width+7)/8||id.y>=(height+7)/8)return;
    int2 origin=int2(id.xy)*8;
    float3 forward=findMotion(origin,false);
    float3 backward=findMotion(origin,true);
    // A conservative local confidence gate, not a global scene-cut detector.
    bool reliable=max(forward.z,backward.z)<0.06 &&
                  all(abs(forward.xy+backward.xy)<=float2(1,1));
    motionOut[id.xy]=float4(forward.xy,reliable?1.0:0.0,max(forward.z,backward.z));
}
[numthreads(8,8,1)]
void interpolate(uint3 id:SV_DispatchThreadID) {
    if(id.x>=width||id.y>=height)return;
    float4 motion=motionIn.Load(int3(id.xy/8,0));
    float t=saturate(phase);
    // Never blend across an unreliable block. Endpoint fallback may be
    // discontinuous, but avoids inventing a confident motion vector.
    if(motion.z<0.5) {
        outputLuma[id.xy]=t<0.5?samplePrev(int2(id.xy)):sampleNext(int2(id.xy));
        return;
    }
    float2 p=float2(id.xy)+0.5;
    float2 size=float2(width,height);
    float a=previousFrame.SampleLevel(linearClamp,(p-motion.xy*t)/size,0);
    float b=nextFrame.SampleLevel(linearClamp,(p+motion.xy*(1-t))/size,0);
    outputLuma[id.xy]=lerp(a,b,t);
}
)HLSL";
