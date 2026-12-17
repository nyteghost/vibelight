#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone planar video block-motion experiment, not a live frame generator.
inline constexpr char kFrameInterpolationCompute[] = R"HLSL(
Texture2D<float> previousFrame : register(t0);
Texture2D<float> nextFrame : register(t1);
Texture2D<float4> motionIn : register(t2);
RWTexture2D<float4> motionOut : register(u0);
RWTexture2D<float> outputLuma : register(u1);
Texture2D<float2> previousChroma : register(t3);
Texture2D<float2> nextChroma : register(t4);
RWTexture2D<float2> outputChroma : register(u2);
Texture2D<float> sceneIn : register(t5);
RWTexture2D<float> sceneOut : register(u3);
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
float searchCost(int2 origin,int2 delta,bool reverse,float bestRank,float penalty) {
    float cost=0.0;
    [loop] for(int j=0;j<8;j+=2) {
        [loop] for(int i=0;i<8;i+=2) {
            int2 p=origin+int2(i,j);
            float a=reverse?sampleNext(p):samplePrev(p);
            float b=reverse?samplePrev(p+delta):sampleNext(p+delta);
            cost+=abs(a-b);
        }
#ifdef PRUNE_MOTION_SEARCH
        // Remaining absolute differences are nonnegative. Abandon only if
        // the partial ranked cost is already strictly worse, with a small
        // floating-point margin. Preserve candidate order and tie behavior.
        if(cost/16.0+penalty>bestRank+0.000001)return cost/16.0;
#endif
    }
    return cost/16.0;
}
float3 findMotion(int2 origin,bool reverse) {
    float best=searchCost(origin,int2(0,0),reverse,2.0,0.0);
    // Exact static match is the minimum possible ranked cost.
    if(best==0.0)return float3(0,0,0);
    float bestRank=best;
    int2 move=int2(0,0);
    [loop] for(int dy=-4;dy<=4;dy++){
        [loop] for(int dx=-4;dx<=4;dx++){
            if(dx==0&&dy==0)continue;
            float penalty=0.0001*float(abs(dx)+abs(dy));
#ifdef PRUNE_MOTION_SEARCH
            if(penalty>bestRank+0.000001)continue;
#endif
            float err=searchCost(origin,int2(dx,dy),reverse,bestRank,penalty);
            float rank=err+penalty;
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
    // Compare the reverse match at the forward-displaced origin.
    float3 backward=findMotion(origin+int2(forward.xy),true);
    // A conservative local confidence gate, not a global scene-cut detector.
    bool reliable=max(forward.z,backward.z)<0.06 &&
                  all(abs(forward.xy+backward.xy)<=float2(1,1));
    motionOut[id.xy]=float4(forward.xy,reliable?1.0:0.0,max(forward.z,backward.z));
}
// One bounded 64-thread group reduces the entire motion field. No CPU
// readback is required for the interpolation shaders to consume this flag.
groupshared uint unreliable[64];
groupshared uint highResidual[64];
[numthreads(64,1,1)]
void classifyScene(uint tid:SV_GroupIndex) {
    uint bw=(width+7)/8,bh=(height+7)/8,total=bw*bh;
    uint bad=0,high=0;
    for(uint k=tid;k<total;k+=64){
        float4 m=motionIn.Load(int3(k%bw,k/bw,0));
        bad+=(m.z<0.5)?1:0;
        high+=(m.w>=0.12)?1:0;
    }
    unreliable[tid]=bad;highResidual[tid]=high;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for(uint step=32;step>0;step>>=1){
        if(tid<step){
            unreliable[tid]+=unreliable[tid+step];
            highResidual[tid]+=highResidual[tid+step];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if(tid==0)sceneOut[uint2(0,0)]=(unreliable[0]*4>=total*3 &&
                                    highResidual[0]*5>=total*3)?1.0:0.0;
}
// Explicit fractional interpolation makes the reference independent of the
// hardware sampler's subtexel quantization. Coordinates are texel centers
// expressed as integer indices, not normalized UVs.
float bilinearLuma(float2 p,bool reverse) {
    int2 q=int2(floor(p));
    float2 f=frac(p);
    float a=reverse?sampleNext(q):samplePrev(q);
    float b=reverse?sampleNext(q+int2(1,0)):samplePrev(q+int2(1,0));
    float c=reverse?sampleNext(q+int2(0,1)):samplePrev(q+int2(0,1));
    float d=reverse?sampleNext(q+int2(1,1)):samplePrev(q+int2(1,1));
    return lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y);
}
[numthreads(8,8,1)]
void interpolate(uint3 id:SV_DispatchThreadID) {
    if(id.x>=width||id.y>=height)return;
    float4 motion=motionIn.Load(int3(id.xy/8,0));
    float t=saturate(phase);
    // Never blend across an unreliable block. Endpoint fallback may be
    // discontinuous, but avoids inventing a confident motion vector.
    if(sceneIn.Load(int3(0,0,0))>0.5 || motion.z<0.5) {
        outputLuma[id.xy]=t<0.5?samplePrev(int2(id.xy)):sampleNext(int2(id.xy));
        return;
    }
    float2 p=float2(id.xy);
    float a=bilinearLuma(p-motion.xy*t,false);
    float b=bilinearLuma(p+motion.xy*(1-t),true);
    outputLuma[id.xy]=lerp(a,b,t);
}
float2 chromaAt(int2 p,bool reverse) {
    int2 last=int2((width+1)/2,(height+1)/2)-1;
    p=clamp(p,int2(0,0),last);
    return reverse?nextChroma.Load(int3(p,0)):previousChroma.Load(int3(p,0));
}
float2 bilinearChroma(float2 p,bool reverse) {
    int2 q=int2(floor(p));
    float2 f=frac(p);
    return lerp(lerp(chromaAt(q,reverse),chromaAt(q+int2(1,0),reverse),f.x),
                lerp(chromaAt(q+int2(0,1),reverse),chromaAt(q+int2(1,1),reverse),f.x),f.y);
}
[numthreads(8,8,1)]
void interpolateChroma(uint3 id:SV_DispatchThreadID) {
    if(id.x>=(width+1)/2||id.y>=(height+1)/2)return;
    // For centered 4:2:0 with the same siting on both inputs, each
    // chroma sample covers a 2x2 luma region. Motion is in luma pixels.
    float4 motion=motionIn.Load(int3(id.xy/4,0));
    float t=saturate(phase);
    if(sceneIn.Load(int3(0,0,0))>0.5 || motion.z<0.5) {
        outputChroma[id.xy]=chromaAt(int2(id.xy),t>=0.5);
        return;
    }
    float2 p=float2(id.xy);
    float2 d=motion.xy*0.5;
    outputChroma[id.xy]=lerp(bilinearChroma(p-d*t,false),
                            bilinearChroma(p+d*(1-t),true),t);
}
)HLSL";
