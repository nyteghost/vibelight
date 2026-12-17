// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include "streaming/video/ffmpeg-renderers/d3d11frameinterpolation.h"
#include "streaming/video/ffmpeg-renderers/d3d11framegenerationprocessor.h"
#include "streaming/video/ffmpeg-renderers/d3d11framedecodersnapshot.h"
#include "streaming/video/ffmpeg-renderers/d3d11framegenerationpipeline.h"
#include "streaming/video/ffmpeg-renderers/d3d11generatedvideodraw.h"
#include <chrono>
#include <thread>
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr,const char* msg) {
    if(FAILED(hr)){std::fprintf(stderr,"%s: %08lx\n",msg,(unsigned long)hr);throw std::runtime_error(msg);}
}
static void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
constexpr UINT W=32,H=32;
struct Surface {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
};
static Surface makeSurface(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT fmt,const float* initial=nullptr) {
    Surface s;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w;desc.Height=h;desc.MipLevels=1;desc.ArraySize=1;desc.Format=fmt;
    desc.SampleDesc.Count=1;desc.Usage=initial?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DEFAULT;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(initial?0:D3D11_BIND_UNORDERED_ACCESS);
    D3D11_SUBRESOURCE_DATA data{};data.pSysMem=initial;data.SysMemPitch=w*(fmt==DXGI_FORMAT_R32G32_FLOAT?8:fmt==DXGI_FORMAT_R32G32B32A32_FLOAT?16:4);
    check(d->CreateTexture2D(&desc,initial?&data:nullptr,s.tex.GetAddressOf()),"texture");
    check(d->CreateShaderResourceView(s.tex.Get(),nullptr,s.srv.GetAddressOf()),"SRV");
    if(!initial)check(d->CreateUnorderedAccessView(s.tex.Get(),nullptr,s.uav.GetAddressOf()),"UAV");
    return s;
}
static std::vector<float> readback(ID3D11Device* d,ID3D11DeviceContext* ctx,ID3D11Texture2D* tex,UINT channels) {
    D3D11_TEXTURE2D_DESC desc{};tex->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc,nullptr,staging.GetAddressOf()),"staging");
    ctx->CopyResource(staging.Get(),tex);
    D3D11_MAPPED_SUBRESOURCE map{};check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"Map");
    std::vector<float> result(desc.Width*desc.Height*channels);
    for(UINT y=0;y<desc.Height;y++){
        auto row=reinterpret_cast<const float*>(static_cast<const char*>(map.pData)+y*map.RowPitch);
        for(UINT x=0;x<desc.Width*channels;x++)result[y*desc.Width*channels+x]=row[x];
    }
    ctx->Unmap(staging.Get(),0);return result;
}
static void testDecoderSnapshots(ID3D11Device* d,ID3D11DeviceContext* ctx,FrameGenerationProcessor& processor){
    FrameDecoderSnapshot snapshots[2];
    for(auto& snapshot:snapshots)check(snapshot.initialize(d,&D3DCompile),"snapshot initialization");
    constexpr UINT w=32,h=32,pw=40,ph=36;
    auto create=[&](UINT width,UINT height,DXGI_FORMAT fmt,UINT pitch,const unsigned char* data,
                   const unsigned char* decoy,bool array,UINT slice){
        D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=1;td.ArraySize=array?2:1;
        td.Format=fmt;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init[2]{};
        init[0].pSysMem=array?decoy:data;init[0].SysMemPitch=pitch;init[1].pSysMem=data;init[1].SysMemPitch=pitch;
        ComPtr<ID3D11Texture2D> tex;check(d->CreateTexture2D(&td,init,tex.GetAddressOf()),"snapshot source");
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.Format=fmt;
        vd.ViewDimension=array?D3D11_SRV_DIMENSION_TEXTURE2DARRAY:D3D11_SRV_DIMENSION_TEXTURE2D;
        if(array){vd.Texture2DArray.MipLevels=1;vd.Texture2DArray.FirstArraySlice=slice;vd.Texture2DArray.ArraySize=1;}
        else vd.Texture2D.MipLevels=1;
        ComPtr<ID3D11ShaderResourceView> view;check(d->CreateShaderResourceView(tex.Get(),&vd,view.GetAddressOf()),"snapshot source view");
        return view;
    };
    auto pixels=[&](ID3D11ShaderResourceView* view,UINT channels){
        require(view!=nullptr,"snapshot missing view");
        ComPtr<ID3D11Resource> r;view->GetResource(r.GetAddressOf());
        ComPtr<ID3D11Texture2D> t;check(r.As(&t),"snapshot texture");
        return readback(d,ctx,t.Get(),channels);
    };
    std::vector<unsigned char> y(pw*ph,255),uv(pw*ph/2,255),decoy(pw*ph,0);
    for(UINT row=0;row<h;row++)for(UINT x=0;x<w;x++)y[row*pw+x]=static_cast<unsigned char>(16+(x*7+row*11)%220);
    for(UINT row=0;row<h/2;row++)for(UINT x=0;x<w;x++)uv[row*pw+x]=static_cast<unsigned char>(32+(x*3+row*13)%190);
    for(int array=0;array<2;array++){
        auto yv=create(pw,ph,DXGI_FORMAT_R8_UNORM,pw,y.data(),decoy.data(),array,array?1:0);
        auto cv=create(pw/2,ph/2,DXGI_FORMAT_R8G8_UNORM,pw,uv.data(),decoy.data(),array,array?1:0);
        if(array){
            auto wrong=create(pw/2,ph/2,DXGI_FORMAT_R8G8_UNORM,pw,uv.data(),decoy.data(),true,0);
            require(!snapshots[0].capture(ctx,yv.Get(),wrong.Get(),w,h).luma,"mismatched slice accepted");
        }
        require(!snapshots[0].capture(ctx,yv.Get(),cv.Get(),w+1,h).luma,"odd active width accepted");
        require(!snapshots[0].capture(ctx,yv.Get(),cv.Get(),pw+2,h).luma,"oversized active width accepted");
        auto a=snapshots[0].capture(ctx,yv.Get(),cv.Get(),w,h);
        auto b=snapshots[1].capture(ctx,yv.Get(),cv.Get(),w,h);
        require(a.luma&&a.chroma&&b.luma&&b.chroma&&a.luma!=b.luma,"snapshot allocation failed");
        auto l=pixels(a.luma,1),c=pixels(a.chroma,2);
        for(UINT row=0;row<h;row++)for(UINT x=0;x<w;x++)
            require(std::abs(l[row*w+x]-y[row*pw+x]/255.0f)<0.00001f,"luma padding/slice mismatch");
        for(UINT row=0;row<h/2;row++)for(UINT x=0;x<w;x++)
            require(std::abs(c[row*w+x]-uv[row*pw+x]/255.0f)<0.00001f,"chroma padding/slice mismatch");
        require(processor.beginPair(ctx,{a.luma,a.chroma},{b.luma,b.chroma},w,h),"snapshot pair rejected");
        auto out=processor.render(ctx,0.5f);
        auto lo=pixels(out.luma,1),co=pixels(out.chroma,2);
        for(size_t i=0;i<l.size();i++)require(std::abs(lo[i]-l[i])<0.00001f,"snapshot interpolation luma");
        for(size_t i=0;i<c.size();i++)require(std::abs(co[i]-c[i])<0.00001f,"snapshot interpolation chroma");
        processor.invalidate();
        require(snapshots[0].capture(ctx,yv.Get(),cv.Get(),w,h).luma==a.luma,"snapshot allocation not reused");
        snapshots[0].invalidate();require(!snapshots[0].views().luma,"invalid snapshot visible");
        std::printf("Padded %s UNORM decoder-view snapshot and interpolation passed\n",array?"array":"2D");
    }
    // WARP support for actual NV12 views varies. Explicitly report whether
    // this resource is available; if available, it must pass pixel checks.
    D3D11_TEXTURE2D_DESC td{};td.Width=pw;td.Height=ph;td.MipLevels=1;td.ArraySize=1;
    td.Format=DXGI_FORMAT_NV12;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> nv;
    HRESULT hr=d->CreateTexture2D(&td,nullptr,nv.GetAddressOf());
    if(FAILED(hr)){std::printf("Actual NV12 WARP texture unavailable: 0x%08lx (not validated)\n",(unsigned long)hr);return;}
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};vd.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;vd.Texture2D.MipLevels=1;
    ComPtr<ID3D11ShaderResourceView> ny,nuv;
    vd.Format=DXGI_FORMAT_R8_UNORM;hr=d->CreateShaderResourceView(nv.Get(),&vd,ny.GetAddressOf());
    if(SUCCEEDED(hr)){vd.Format=DXGI_FORMAT_R8G8_UNORM;hr=d->CreateShaderResourceView(nv.Get(),&vd,nuv.GetAddressOf());}
    if(FAILED(hr)){std::printf("Actual NV12 WARP plane views unavailable: 0x%08lx (not validated)\n",(unsigned long)hr);return;}
    std::vector<unsigned char> packed=y;packed.insert(packed.end(),uv.begin(),uv.end());
    ctx->UpdateSubresource(nv.Get(),0,nullptr,packed.data(),pw,0);
    auto result=snapshots[0].capture(ctx,ny.Get(),nuv.Get(),w,h);
    auto l=pixels(result.luma,1),c=pixels(result.chroma,2);
    for(UINT row=0;row<h;row++)for(UINT x=0;x<w;x++)
        require(std::abs(l[row*w+x]-y[row*pw+x]/255.0f)<0.00001f,"NV12 luma mismatch");
    for(UINT row=0;row<h/2;row++)for(UINT x=0;x<w;x++)
        require(std::abs(c[row*w+x]-uv[row*pw+x]/255.0f)<0.00001f,"NV12 chroma mismatch");
    std::puts("Actual synthetic NV12 WARP plane snapshot passed");
}
static void testGeneratedDraw(ID3D11Device* d,ID3D11DeviceContext* ctx){
    GeneratedVideoDraw draw;check(draw.initialize(d,&D3DCompile),"generated draw init");
    FrameGenerationProcessor proc;check(proc.initialize(d,&D3DCompile),"draw processor init");
    constexpr UINT w=32,h=32,tw=64,th=32;
    D3D11_TEXTURE2D_DESC td{};td.Width=tw;td.Height=th;td.ArraySize=1;td.MipLevels=1;
    td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target;ComPtr<ID3D11RenderTargetView> rtv;
    check(d->CreateTexture2D(&td,nullptr,target.GetAddressOf()),"generated RGB target");
    check(d->CreateRenderTargetView(target.Get(),nullptr,rtv.GetAddressOf()),"generated RTV");
    for(int limited=0;limited<2;limited++){
        std::vector<float> y(w*h,0.5f),uv(w*h/2);
        for(size_t i=0;i<uv.size();i+=2){uv[i]=100.0f/255;uv[i+1]=160.0f/255;}
        auto a=makeSurface(d,w,h,DXGI_FORMAT_R32_FLOAT,y.data());
        auto c=makeSurface(d,w/2,h/2,DXGI_FORMAT_R32G32_FLOAT,uv.data());
        require(proc.beginPair(ctx,{a.srv.Get(),c.srv.Get()},{a.srv.Get(),c.srv.Get()},w,h),"draw source pair");
        auto o=proc.render(ctx,0.5f);
        require(!draw.draw(ctx,rtv.Get(),o.luma,o.chroma,w,h,limited,false),"unknown color accepted");
        require(!draw.draw(ctx,rtv.Get(),o.luma,o.chroma,w+2,h,limited,true),"invalid dimensions accepted");
        require(draw.draw(ctx,rtv.Get(),o.luma,o.chroma,w,h,limited,true),"generated RGB draw");
        auto pixels=readback(d,ctx,target.Get(),4);
        float lum=(0.5f-(limited?16.0f/255:0))*(limited?255.0f/219:1);
        float u=(100.0f/255-128.0f/255)*(limited?255.0f/224:1);
        float v=(160.0f/255-128.0f/255)*(limited?255.0f/224:1);
        float expected[]={lum+1.5748f*v,lum-0.187324f*u-0.468124f*v,lum+1.8556f*u,1};
        for(UINT row=0;row<th;row++)for(UINT x=0;x<tw;x++)for(UINT ch=0;ch<4;ch++){
            float want=(x<16||x>=48)?(ch==3?1.0f:0.0f):expected[ch];
            float actual=pixels[(row*tw+x)*4+ch];
            require(std::isfinite(actual)&&std::abs(actual-want)<0.0001f,"generated RGB/letterbox mismatch");
        }
        proc.invalidate();
        std::printf("Generated BT.709 %s-range RGB draw and letterbox passed\n",limited?"limited":"full");
    }
    ctx->ClearState();
}
static void testPipeline(ID3D11Device* d,ID3D11DeviceContext* ctx){
    using Pipeline=FrameGenerationPipeline;
    using Clock=std::chrono::steady_clock;
    Pipeline p;check(p.initialize(d,ctx,&D3DCompile,true),"pipeline init");
    Pipeline::Config config{32,32,24,48,2,false,false,7,5000};
    require(p.configure(config),"pipeline configure");
    auto make=[&](UINT w,UINT h,DXGI_FORMAT fmt,UINT pitch,const unsigned char* bytes){
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=1;td.ArraySize=1;
        td.Format=fmt;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=bytes;init.SysMemPitch=pitch;
        ComPtr<ID3D11Texture2D> tex;ComPtr<ID3D11ShaderResourceView> v;
        check(d->CreateTexture2D(&td,&init,tex.GetAddressOf()),"pipeline texture");
        check(d->CreateShaderResourceView(tex.Get(),nullptr,v.GetAddressOf()),"pipeline SRV");
        return v;
    };
    std::vector<unsigned char> y(32*32),uv(32*16,128);
    for(UINT i=0;i<y.size();i++)y[i]=static_cast<unsigned char>(16+i%220);
    auto a=make(32,32,DXGI_FORMAT_R8_UNORM,32,y.data());
    auto c=make(16,16,DXGI_FORMAT_R8G8_UNORM,32,uv.data());
    Pipeline::SourceFrame first{{1,100000,7},{a.Get(),c.Get()},123};
    Pipeline::SourceFrame next{{2,141666,7},{a.Get(),c.Get()},123};
    require(!p.beginPair(first,next,141666,183332,1000,false,false),"cold budget admitted");
    auto wrong=next;wrong.colorIdentity=124;
    require(!p.calibrateOffline(first,wrong,150000),"color mismatch admitted");
    require(!p.beginPair(first,next,141666,183332,1000,true,false),"real priority violated");
    // Use deterministic monotonic timestamps for policy tests; Flush and
    // bounded waits are in the test only, never in the pipeline.
    uint64_t now=200000;
    for(unsigned i=0;i<8;i++){
        require(p.calibrateOffline(first,next,now),"offline calibration");
        ctx->Flush();
        auto deadline=Clock::now()+std::chrono::milliseconds(100);
        do {p.poll(now+100);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        while(Clock::now()<deadline);
        now+=1000;
        if(p.estimate(now).valid)break;
    }
    require(p.estimate(now).valid,"pipeline timing did not warm up");
    // Admission itself depends on measured cost; do not assume a slow
    // software runner is capable of real-time generation.
    if(p.allows(now)){
        first.source={3,now,7};next.source={4,now+41666,7};
        require(p.beginPair(first,next,now+41666,now+83332,1000,false,false),"warm pair rejected");
        auto prepared=p.prepare(now+41666,1000,now+83332,1000,false);
        if(prepared.wakeUs)prepared=p.prepare(prepared.wakeUs,1000,now+83332,1000,false);
        require(prepared.ticket.token&&prepared.views.luma&&prepared.views.chroma,"no generated ticket");
        auto token=prepared.ticket.token;
        require(!p.finish(token,Pipeline::Controller::Result::Accepted),"unauthorized submission counted");
        require(p.authorize(token,prepared.ticket.targetUs,now+83332,1000,false),"authorization");
        require(p.finish(token,Pipeline::Controller::Result::Accepted),"simulated native acceptance");
        require(!p.finish(token,Pipeline::Controller::Result::Accepted),"duplicate finish");
        require(p.counters().accepted==1,"counter mismatch");
        require(!p.beginPair(first,next,now+41666,now+83332,1000,false,false),"duplicate source admitted");
        std::puts("Unified pipeline generated ticket, authorization and accounting passed (simulated presentation)");
    }else std::puts("Unified pipeline budget rejected measured WARP workload; no generated submission");
    config.epoch=8;require(p.configure(config),"epoch reset");
    require(!p.estimate(now).valid,"stale timing after reset");
    require(!p.beginPair(first,next,now+41666,now+83332,1000,false,false),"old epoch admitted");
    require(!p.prepare(now,1000,now+83332,1000,false).ticket.token,"stale ticket after reset");
    std::puts("Unified pipeline cold-budget, color identity and epoch checks passed");
}
int main(){
    try{
        ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,d.GetAddressOf(),nullptr,ctx.GetAddressOf()),"WARP");
        FrameGenerationProcessor processor;
        check(processor.initialize(d.Get(), &D3DCompile),"processor initialization");
        FrameGenerationProcessor pruned;
        check(pruned.initialize(d.Get(), &D3DCompile,true),"pruned processor initialization");
        auto pixels=[&](ID3D11ShaderResourceView* view,UINT channels){
            require(view!=nullptr,"missing processor SRV");
            ComPtr<ID3D11Resource> resource;view->GetResource(resource.GetAddressOf());
            ComPtr<ID3D11Texture2D> tex;check(resource.As(&tex),"output texture");
            return readback(d.Get(),ctx.Get(),tex.Get(),channels);
        };
        // Compare complete motion fields, scene decisions and every output
        // sample, not only the central trusted translation block.
        auto parity=[&](FrameGenerationProcessor::Input a,FrameGenerationProcessor::Input b,UINT w,UINT h){
            require(processor.beginPair(ctx.Get(),a,b,w,h),"reference pair");
            require(pruned.beginPair(ctx.Get(),a,b,w,h),"pruned pair");
            auto compare=[&](ID3D11ShaderResourceView* x,ID3D11ShaderResourceView* y,UINT channels,const char* label){
                auto v=pixels(x,channels),u=pixels(y,channels);
                require(v.size()==u.size(),"parity size mismatch");
                for(size_t i=0;i<v.size();i++){
                    if(!std::isfinite(v[i])||!std::isfinite(u[i])||std::abs(v[i]-u[i])>0.000001f){
                        std::fprintf(stderr,"%s mismatch index=%zu ref=%.9f pruned=%.9f\n",label,i,v[i],u[i]);
                        throw std::runtime_error("pruned search parity");
                    }
                }
            };
            compare(processor.motionView(),pruned.motionView(),4,"motion");
            compare(processor.sceneView(),pruned.sceneView(),1,"scene");
            const float phases[]={0.25f,1.0f/3,0.5f,2.0f/3,0.75f};
            for(float t:phases){
                auto x=processor.render(ctx.Get(),t),y=pruned.render(ctx.Get(),t);
                compare(x.luma,y.luma,1,"luma");compare(x.chroma,y.chroma,2,"chroma");
            }
            processor.invalidate();pruned.invalidate();
        };
        for(int scenario=0;scenario<4;scenario++){
            std::vector<float> a(W*H),b(W*H);
            UINT seed=17;
            for(auto& v:a){seed=1664525u*seed+1013904223u;v=scenario>=2?0.0f:float(seed>>16)/65535.0f;}
            for(UINT y=0;y<H;y++)for(UINT x=0;x<W;x++)b[y*W+x]=scenario==3?((x>=8&&x<16&&y>=8&&y<16)?0.0f:1.0f):scenario==2?1.0f:a[y*W+(scenario==1?(x>=2?x-2:0):x)];
            auto prev=makeSurface(d.Get(),W,H,DXGI_FORMAT_R32_FLOAT,a.data());
            auto next=makeSurface(d.Get(),W,H,DXGI_FORMAT_R32_FLOAT,b.data());
            std::vector<float> ca(W*H/2),cbPixels(W*H/2);
            for(UINT y=0;y<H/2;y++)for(UINT x=0;x<W/2;x++){
                size_t k=(y*(W/2)+x)*2;
                ca[k]=scenario>=2?0.2f:float((x*11+y*3)%19)/18;
                ca[k+1]=scenario>=2?0.8f:float((x*5+y*7)%17)/16;
            }
            for(UINT y=0;y<H/2;y++)for(UINT x=0;x<W/2;x++)for(UINT c=0;c<2;c++){
                UINT from=scenario==1?(x?x-1:0):x;
                cbPixels[(y*(W/2)+x)*2+c]=scenario>=2?(c?0.1f:0.9f):ca[(y*(W/2)+from)*2+c];
            }
            auto chromaA=makeSurface(d.Get(),W/2,H/2,DXGI_FORMAT_R32G32_FLOAT,ca.data());
            auto chromaB=makeSurface(d.Get(),W/2,H/2,DXGI_FORMAT_R32G32_FLOAT,cbPixels.data());
            FrameGenerationProcessor::Input aViews{prev.srv.Get(),chromaA.srv.Get()};
            FrameGenerationProcessor::Input bViews{next.srv.Get(),chromaB.srv.Get()};
            require(!processor.beginPair(ctx.Get(),aViews,bViews,W+1,H),"invalid dimensions accepted");
            require(!processor.render(ctx.Get(),0.5f).luma,"stale pair remained valid");
            require(processor.beginPair(ctx.Get(),aViews,bViews,W,H),"begin pair failed");
            auto motion=pixels(processor.motionView(),4);
            auto scene=pixels(processor.sceneView(),1);
            size_t m=(1*(W/8)+1)*4;
            require(scene[0]==(scenario>=2?1.0f:0.0f),"wrong global scene decision");
            if(scenario==2)require(motion[m+2]==0.0f,"cut block incorrectly trusted");
            else require(std::abs(motion[m]-(scenario==1?2.0f:0.0f))<0.01f &&
                         std::abs(motion[m+1])<0.01f && motion[m+2]==1.0f,"wrong central motion");
            require(!processor.render(ctx.Get(),-0.5f).luma,"invalid phase accepted");
            ID3D11ShaderResourceView* reused=nullptr;
            // Check all phases of 2x, 3x and 4x, including endpoint fallback.
            const float phases[]={0.25f,1.0f/3,0.5f,2.0f/3,0.75f};
            for(float t:phases){
                auto generated=processor.render(ctx.Get(),t);
                require(generated.luma&&generated.chroma,"interpolation dispatch failed");
                if(reused)require(reused==generated.luma,"output not reused");
                reused=generated.luma;
                auto actual=pixels(generated.luma,1);
                for(UINT y=8;y<16;y++)for(UINT x=8;x<16;x++){
                    float want;
                    if(scenario>=2)want=t<0.5f?a[y*W+x]:b[y*W+x];
                    else if(scenario==0)want=a[y*W+x];
                    else {
                        float px=float(x)-2*t;UINT lo=UINT(std::floor(px));
                        float f=px-lo;want=a[y*W+lo]*(1-f)+a[y*W+lo+1]*f;
                    }
                    if(!std::isfinite(actual[y*W+x])||std::abs(actual[y*W+x]-want)>=0.002f){
                        std::fprintf(stderr,"Luma mismatch scenario=%d phase=%.6f x=%u y=%u got=%.8f expected=%.8f\n",scenario,t,x,y,actual[y*W+x],want);
                        throw std::runtime_error("interpolation pixel mismatch");
                    }
                }
                auto actualC=pixels(generated.chroma,2);
                for(UINT y=4;y<8;y++)for(UINT x=4;x<8;x++)for(UINT c=0;c<2;c++){
                    size_t index=(y*(W/2)+x)*2+c;
                    float want;
                    if(scenario>=2)want=t<0.5f?ca[index]:cbPixels[index];
                    else if(scenario==0)want=ca[index];
                    else {
                        float px=float(x)-t;UINT lo=UINT(std::floor(px));
                        float f=px-lo;size_t k=(y*(W/2)+lo)*2+c;
                        want=ca[k]*(1-f)+ca[k+2]*f;
                    }
                    if(!std::isfinite(actualC[index])||std::abs(actualC[index]-want)>=0.002f){
                        std::fprintf(stderr,"Chroma mismatch scenario=%d phase=%.6f x=%u y=%u component=%u got=%.8f expected=%.8f\n",scenario,t,x,y,c,actualC[index],want);
                        throw std::runtime_error("chroma pixel mismatch");
                    }
                }
            }
            processor.invalidate();
            require(!processor.render(ctx.Get(),0.5f).luma,"invalidated pair rendered");
            parity(aViews,bViews,W,H);
            ctx->ClearState();
            std::printf("Scenario %d motion, global scene flag, luma and chroma phase checks passed\n",scenario);
        }
        // Additional mixed patterns: odd dimensions, independent random
        // frames, gradients, repeated texture, diagonal and edge motion.
        for(int kind=0;kind<6;kind++){
            constexpr UINT w=35,h=27,cw=(w+1)/2,ch=(h+1)/2;
            std::vector<float> a(w*h),b(w*h),uv(cw*ch*2);
            UINT seed=12345+kind;
            for(UINT y=0;y<h;y++)for(UINT x=0;x<w;x++){
                seed=1664525u*seed+1013904223u;
                a[y*w+x]=kind==1?float(x+y)/float(w+h):kind==2?float((x+y)%4)/3:float(seed>>16)/65535;
            }
            for(UINT y=0;y<h;y++)for(UINT x=0;x<w;x++){
                seed=1664525u*seed+1013904223u;
                int dx=kind==3?4:kind==4?-3:2,dy=kind==3?4:kind==4?2:-1;
                int sx=int(x)-dx,sy=int(y)-dy;
                sx=sx<0?0:sx>=int(w)?int(w)-1:sx;
                sy=sy<0?0:sy>=int(h)?int(h)-1:sy;
                b[y*w+x]=kind==0?float(seed>>16)/65535:a[sy*w+sx];
                if(kind==5)b[y*w+x]=0.9f*b[y*w+x]+0.05f;
            }
            for(size_t i=0;i<uv.size();i++)uv[i]=float(i%19)/18;
            auto av=makeSurface(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,a.data());
            auto bv=makeSurface(d.Get(),w,h,DXGI_FORMAT_R32_FLOAT,b.data());
            auto cv=makeSurface(d.Get(),cw,ch,DXGI_FORMAT_R32G32_FLOAT,uv.data());
            parity({av.srv.Get(),cv.srv.Get()},{bv.srv.Get(),cv.srv.Get()},w,h);
        }
        puts("Pruned/exhaustive full-field and all-phase parity passed (10 fixtures)");
        testDecoderSnapshots(d.Get(),ctx.Get(),processor);
        testPipeline(d.Get(),ctx.Get());
        testGeneratedDraw(d.Get(),ctx.Get());
        puts("D3D11 standalone planar motion estimation and interpolation passed");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
