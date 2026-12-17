// SPDX-License-Identifier: GPL-3.0-or-later
// Native API smoke test on an unattached composition swapchain. No live
// display, decoded video, or actual playout deadlines are asserted.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdio>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <vector>
#include "streaming/video/ffmpeg-renderers/d3d11generateddxgipresenter.h"
using Microsoft::WRL::ComPtr;
using Presenter=GeneratedDxgiPresenter;
static void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
static void check(HRESULT hr,const char* msg){
    if(FAILED(hr)){std::fprintf(stderr,"%s: 0x%08lx\n",msg,(unsigned long)hr);throw std::runtime_error(msg);}
}
static ComPtr<ID3D11ShaderResourceView> plane(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT fmt,const unsigned char* bytes){
    D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.ArraySize=1;td.MipLevels=1;td.Format=fmt;
    td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};init.pSysMem=bytes;init.SysMemPitch=w*(fmt==DXGI_FORMAT_R8_UNORM?1:2);
    ComPtr<ID3D11Texture2D> tex;ComPtr<ID3D11ShaderResourceView> view;
    check(d->CreateTexture2D(&td,&init,tex.GetAddressOf()),"source plane");
    check(d->CreateShaderResourceView(tex.Get(),nullptr,view.GetAddressOf()),"source view");
    return view;
}
int main(){
    try{
        using S=Presenter::Status;
        require(Presenter::classify(S_OK)==S::Accepted,"S_OK mapping");
        require(Presenter::classify(DXGI_ERROR_WAS_STILL_DRAWING)==S::Busy,"busy mapping");
        require(Presenter::classify(DXGI_STATUS_OCCLUDED)==S::NonDisplay,"occluded mapping");
        require(Presenter::classify(DXGI_ERROR_DEVICE_REMOVED)==S::Error,"device error mapping");
        ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            &level,1,D3D11_SDK_VERSION,d.GetAddressOf(),nullptr,ctx.GetAddressOf()),"WARP");
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIFactory2> factory;
        check(d.As(&dxgi),"DXGI device");
        check(dxgi->GetAdapter(adapter.GetAddressOf()),"DXGI adapter");
        check(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())),"DXGI factory");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=64;desc.Height=64;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;
        desc.Scaling=DXGI_SCALING_STRETCH;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
        ComPtr<IDXGISwapChain1> chain;
        HRESULT hr=factory->CreateSwapChainForComposition(d.Get(),&desc,nullptr,chain.GetAddressOf());
        // A headless runner may lack composition support. Distinguish it
        // from successful native submission; do not claim display coverage.
        if(hr==DXGI_ERROR_UNSUPPORTED||hr==DXGI_ERROR_NOT_CURRENTLY_AVAILABLE||hr==E_NOTIMPL){
            std::printf("Native composition swapchain unavailable (0x%08lx); native submission NOT validated\n",(unsigned long)hr);
            return 0;
        }
        check(hr,"composition swapchain");
        Presenter presenter;check(presenter.initialize(d.Get(),ctx.Get(),&D3DCompile),"native presenter");
        FrameGenerationPipeline pipeline;
        check(pipeline.initialize(d.Get(),ctx.Get(),&D3DCompile,true),"pipeline");
        require(pipeline.configure({32,32,24,48,2,false,false,7,5000}),"configure");
        std::vector<unsigned char> y(1024),uv(512,128);
        for(UINT i=0;i<y.size();i++)y[i]=static_cast<unsigned char>(16+i%220);
        auto l=plane(d.Get(),32,32,DXGI_FORMAT_R8_UNORM,y.data());
        auto c=plane(d.Get(),16,16,DXGI_FORMAT_R8G8_UNORM,uv.data());
        FrameGenerationPipeline::SourceFrame a{{1,100000,7},{l.Get(),c.Get()},123};
        auto b=a;b.source={2,141666,7};
        uint64_t now=200000;
        for(unsigned i=0;i<8&&!pipeline.estimate(now).valid;i++){
            require(pipeline.calibrateOffline(a,b,now),"offline timing");
            ctx->Flush();
            const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(50);
            do{pipeline.poll(now+100);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            while(std::chrono::steady_clock::now()<end);
            now+=1000;
        }
        require(pipeline.estimate(now).valid,"no timing samples");
        if(!pipeline.allows(now)){
            puts("Measured software workload rejected; native submission NOT validated");return 0;
        }
        // Synthetic monotonic policy clock, not a measured display cadence.
        a.source={3,now,7};b.source={4,now+41666,7};
        uint64_t t=now+41666,real=now+83332;
        require(pipeline.beginPair(a,b,t,real,1000,false,false),"native pair");
        // Sentinel normal-renderer state must survive generated drawing,
        // early wake, rejection and successful native submission.
        D3D11_VIEWPORT sentinel{3,5,20,21,0,1};
        auto bindSentinel=[&](){
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            ctx->RSSetViewports(1,&sentinel);
            ID3D11ShaderResourceView* srv=l.Get();
            ctx->PSSetShaderResources(0,1,&srv);
        };
        auto checkSentinel=[&](){
            D3D11_PRIMITIVE_TOPOLOGY topology{};ctx->IAGetPrimitiveTopology(&topology);
            require(topology==D3D11_PRIMITIVE_TOPOLOGY_LINELIST,"IA state not restored");
            UINT n=1;D3D11_VIEWPORT actual{};ctx->RSGetViewports(&n,&actual);
            require(n==1&&actual.TopLeftX==3&&actual.TopLeftY==5&&actual.Width==20&&actual.Height==21,"viewport not restored");
            ComPtr<ID3D11ShaderResourceView> srv;ctx->PSGetShaderResources(0,1,srv.GetAddressOf());
            require(srv.Get()==l.Get(),"normal pixel resource not restored");
        };
        bindSentinel();
        unsigned calls=0;
        auto due=[&](){return Presenter::Deadline{t,real,1000,++calls==2};};
        auto feedback=presenter.tick(pipeline,ctx.Get(),chain.Get(),32,32,true,true,1000,due);
        if(feedback.status==S::Wake){t=feedback.wakeUs;calls=0;
            feedback=presenter.tick(pipeline,ctx.Get(),chain.Get(),32,32,true,true,1000,due);}
        checkSentinel();
        require(feedback.status==S::Rejected&&pipeline.counters().accepted==0,"real-frame preemption failed");
        puts("Native adapter pre-Present real-frame cancellation passed");
        a.source=b.source;b.source={5,now+83332,7};t=b.source.timeUs;real=t+41666;
        require(pipeline.beginPair(a,b,t,real,1000,false,false),"second native pair");
        bindSentinel();
        auto ready=[&](){return Presenter::Deadline{t,real,1000,false};};
        feedback=presenter.tick(pipeline,ctx.Get(),chain.Get(),32,32,true,true,1000,ready);
        if(feedback.status==S::Wake){t=feedback.wakeUs;
            feedback=presenter.tick(pipeline,ctx.Get(),chain.Get(),32,32,true,true,1000,ready);}
        checkSentinel();
        puts("Generated submission restored normal IA, viewport and pixel SRV state");
        require(feedback.token!=0,"no native submission ticket");
        if(feedback.status==S::Accepted){
            require(pipeline.counters().accepted==1,"native accepted counter");
            puts("Actual DXGI Present returned S_OK; generated native submission accepted (unattached, not displayed)");
        }else if(feedback.status==S::Busy||feedback.status==S::NonDisplay){
            require(pipeline.counters().accepted==0,"non-display counted");
            std::printf("Actual DXGI Present returned 0x%08lx; no accepted frame, no retry\n",(unsigned long)feedback.hr);
        }else {check(feedback.hr,"native submission");throw std::runtime_error("native submission not attempted");}
        pipeline.cancelPair();ctx->ClearState();
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
