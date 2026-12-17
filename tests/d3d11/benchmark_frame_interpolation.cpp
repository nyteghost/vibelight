// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone benchmark. Never call the polling loop from live playback.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>
#include "streaming/video/ffmpeg-renderers/d3d11framegenerationprocessor.h"
#include "streaming/video/ffmpeg-renderers/d3d11framegputiming.h"
using Microsoft::WRL::ComPtr;
using Clock=std::chrono::steady_clock;
static void check(HRESULT hr,const char* what){
    if(FAILED(hr)){std::fprintf(stderr,"%s: 0x%08lx\n",what,(unsigned long)hr);throw std::runtime_error(what);}
}
static void require(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
static ComPtr<ID3D11ShaderResourceView> plane(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT format,const float* data){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=1;td.ArraySize=1;
    td.Format=format;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};init.pSysMem=data;init.SysMemPitch=w*(format==DXGI_FORMAT_R32_FLOAT?4:8);
    ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> view;
    check(d->CreateTexture2D(&td,&init,t.GetAddressOf()),"input texture");
    check(d->CreateShaderResourceView(t.Get(),nullptr,view.GetAddressOf()),"input view");
    return view;
}
static ComPtr<ID3D11Query> query(ID3D11Device* d,D3D11_QUERY type){
    D3D11_QUERY_DESC q{};q.Query=type;ComPtr<ID3D11Query> result;
    check(d->CreateQuery(&q,result.GetAddressOf()),"timestamp query");
    return result;
}
template<class T> static bool readQuery(ID3D11DeviceContext* ctx,ID3D11Query* q,T& data,Clock::time_point deadline){
    do{
        HRESULT hr=ctx->GetData(q,&data,sizeof(data),D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(hr==S_OK)return true;
        check(hr,"query result");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }while(Clock::now()<deadline);
    return false;
}
struct Stats{
    std::vector<double> v;
    double percentile(double p){
        std::sort(v.begin(),v.end());
        return v[static_cast<size_t>(std::ceil(p*v.size()))-1];
    }
};
static void run(ID3D11Device* d,ID3D11DeviceContext* ctx,FrameGenerationProcessor& processor,
                UINT w,UINT h,bool moving,int iterations,const char* variant){
    std::vector<float> a(w*h),b(w*h),uv(w*h/2,0.5f);
    UINT seed=123;
    for(auto& v:a){seed=1664525u*seed+1013904223u;v=float(seed>>16)/65535.0f;}
    for(UINT y=0;y<h;y++)for(UINT x=0;x<w;x++)b[y*w+x]=a[y*w+(moving?(x>=2?x-2:0):x)];
    auto av=plane(d,w,h,DXGI_FORMAT_R32_FLOAT,a.data());
    auto bv=plane(d,w,h,DXGI_FORMAT_R32_FLOAT,b.data());
    auto cv=plane(d,w/2,h/2,DXGI_FORMAT_R32G32_FLOAT,uv.data());
    auto disjoint=query(d,D3D11_QUERY_TIMESTAMP_DISJOINT);
    ComPtr<ID3D11Query> ts[5];
    for(auto& q:ts)q=query(d,D3D11_QUERY_TIMESTAMP);
    Stats pair,phase,total,cpu;
    int rejected=0;
    for(int i=-2;i<iterations;i++){
        ctx->Begin(disjoint.Get());
        ctx->End(ts[0].Get());
        auto start=Clock::now();
        require(processor.beginPair(ctx,{av.Get(),cv.Get()},{bv.Get(),cv.Get()},w,h),"begin pair");
        ctx->End(ts[1].Get());
        for(int j=0;j<3;j++){
            auto out=processor.render(ctx,float(j+1)/4);
            require(out.luma&&out.chroma,"interpolation");
            ctx->End(ts[j+2].Get());
        }
        auto end=Clock::now();
        ctx->End(disjoint.Get());
        // Benchmark only: submit and wait with a finite deadline. Never
        // introduce this synchronization into the streaming renderer.
        ctx->Flush();
        const auto deadline=Clock::now()+std::chrono::seconds(20);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info{};
        require(readQuery(ctx,disjoint.Get(),info,deadline),"timestamp query timed out");
        UINT64 t[5]={};
        for(int j=0;j<5;j++)require(readQuery(ctx,ts[j].Get(),t[j],deadline),"timestamp read timed out");
        processor.invalidate();
        if(i<0)continue;
        if(info.Disjoint||!info.Frequency||!std::is_sorted(t,t+5)){++rejected;continue;}
        const auto ms=[&](UINT64 ticks){return double(ticks)*1000.0/double(info.Frequency);};
        pair.v.push_back(ms(t[1]-t[0]));
        for(int j=1;j<4;j++)phase.v.push_back(ms(t[j+1]-t[j]));
        total.v.push_back(ms(t[4]-t[0]));
        cpu.v.push_back(std::chrono::duration<double,std::milli>(end-start).count());
    }
    require(!total.v.empty(),"all timestamp samples disjoint or invalid");
    std::printf("%s %ux%u %s accepted=%zu rejected=%d: pair p50=%.3f ms p95=%.3f ms; phase p50=%.3f ms p95=%.3f ms; pair+3 phases p50=%.3f ms p95=%.3f ms; CPU submission p50=%.3f ms\n",
        variant,w,h,moving?"translated":"static",total.v.size(),rejected,pair.percentile(.5),pair.percentile(.95),
        phase.percentile(.5),phase.percentile(.95),total.percentile(.5),total.percentile(.95),cpu.percentile(.5));
}
static void testAsyncRing(ID3D11Device* d,ID3D11DeviceContext* ctx,FrameGenerationProcessor& processor){
    using namespace vibelight::framegen;
    FrameGpuTiming ring;check(ring.initialize(d,ctx),"async ring init");
    constexpr UINT w=160,h=90;
    std::vector<float> a(w*h,0.5f),uv(w*h/2,0.5f);
    auto av=plane(d,w,h,DXGI_FORMAT_R32_FLOAT,a.data());
    auto cv=plane(d,w/2,h/2,DXGI_FORMAT_R32G32_FLOAT,uv.data());
    require(processor.beginPair(ctx,{av.Get(),cv.Get()},{av.Get(),cv.Get()},w,h),"async pair");
    for(unsigned i=0;i<8;i++){
        require(ring.begin(WorkKind::Phase,7,1000+i),"async begin");
        require(!ring.begin(WorkKind::Phase,7,1000+i),"nested query accepted");
        auto out=processor.render(ctx,0.5f);require(out.luma&&out.chroma,"async render");
        require(ring.end(),"async end");
    }
    require(!ring.begin(WorkKind::Phase,7,2000)&&ring.saturated()==1,"full ring reused pending query");
    // Only the harness flushes/sleeps. Production-facing ring.poll does not.
    ctx->Flush();
    const auto deadline=Clock::now()+std::chrono::seconds(20);
    unsigned accepted=0;
    auto collect=[&](const WorkSample& s){
        require(s.generation==7&&s.kind==WorkKind::Phase&&s.durationUs>0,"async invalid sample");
        ++accepted;
    };
    while(accepted+ring.rejected()<8&&!ring.failed()&&Clock::now()<deadline){
        ring.poll(collect);std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(!ring.failed()&&accepted>0&&accepted+ring.rejected()==8,"async ring did not retire");
    require(ring.begin(WorkKind::Pair,8,2001),"retired slot unavailable");
    require(ring.end(),"final query end");
    processor.invalidate();
    std::printf("Nonblocking query ring: accepted=%u rejected=%llu; saturation and reuse passed\n",accepted,(unsigned long long)ring.rejected());
}
int main(int argc,char** argv){
    try{
        bool hardware=argc==2&&std::strcmp(argv[1],"--hardware")==0;
        require(argc==1||hardware,"Usage: frame_interpolation_benchmark.exe [--hardware]");
        ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,hardware?D3D_DRIVER_TYPE_HARDWARE:D3D_DRIVER_TYPE_WARP,
            nullptr,0,&level,1,D3D11_SDK_VERSION,d.GetAddressOf(),nullptr,ctx.GetAddressOf()),"create device");
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;DXGI_ADAPTER_DESC desc{};
        check(d.As(&dxgi),"DXGI device");
        check(dxgi->GetAdapter(adapter.GetAddressOf()),"adapter");
        check(adapter->GetDesc(&desc),"adapter desc");
        std::printf("Backend: %s; vendor=0x%04x device=0x%04x\n",hardware?"physical adapter requested":"WARP software",desc.VendorId,desc.DeviceId);
        std::printf("Adapter: %ls\n",desc.Description);
        FrameGenerationProcessor processor;
        check(processor.initialize(d.Get(),&D3DCompile),"initialize");
        testAsyncRing(d.Get(),ctx.Get(),processor);
        FrameGenerationProcessor pruned;
        check(pruned.initialize(d.Get(),&D3DCompile,true),"pruned init");
        for(bool moving:{false,true}){
            const UINT widths[]={160,320,640,1280},heights[]={90,180,360,720};
            for(int i=0;i<(hardware?4:2);i++){
                run(d.Get(),ctx.Get(),processor,widths[i],heights[i],moving,hardware?15:5,"exhaustive");
                run(d.Get(),ctx.Get(),pruned,widths[i],heights[i],moving,hardware?15:5,"pruned");
            }
        }
        std::puts("Benchmark completed; excludes decoder, snapshots, rendering, presentation and network.");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
