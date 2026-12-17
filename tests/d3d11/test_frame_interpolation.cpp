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
int main(){
    try{
        ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,d.GetAddressOf(),nullptr,ctx.GetAddressOf()),"WARP");
        FrameGenerationProcessor processor;
        check(processor.initialize(d.Get(), &D3DCompile),"processor initialization");
        auto pixels=[&](ID3D11ShaderResourceView* view,UINT channels){
            require(view!=nullptr,"missing processor SRV");
            ComPtr<ID3D11Resource> resource;view->GetResource(resource.GetAddressOf());
            ComPtr<ID3D11Texture2D> tex;check(resource.As(&tex),"output texture");
            return readback(d.Get(),ctx.Get(),tex.Get(),channels);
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
            ctx->ClearState();
            std::printf("Scenario %d motion, global scene flag, luma and chroma phase checks passed\n",scenario);
        }
        puts("D3D11 standalone planar motion estimation and interpolation passed");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
