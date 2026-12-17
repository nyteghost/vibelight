// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include "streaming/video/ffmpeg-renderers/d3d11frameinterpolation.h"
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
        ComPtr<ID3D11ComputeShader> shaders[3];
        const char* names[]={"estimate","interpolate","interpolateChroma"};
        for(int i=0;i<3;i++){
            ComPtr<ID3DBlob> code,errors;
            HRESULT hr=D3DCompile(kFrameInterpolationCompute,sizeof(kFrameInterpolationCompute)-1,"framegen",nullptr,nullptr,names[i],"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),errors.GetAddressOf());
            if(FAILED(hr)&&errors)std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);
            check(hr,"shader compile");
            check(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,shaders[i].GetAddressOf()),"shader creation");
        }
        D3D11_BUFFER_DESC cbDesc{};cbDesc.ByteWidth=16;cbDesc.Usage=D3D11_USAGE_DEFAULT;cbDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> cb;check(d->CreateBuffer(&cbDesc,nullptr,cb.GetAddressOf()),"constant buffer");
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxAnisotropy=1;sd.ComparisonFunc=D3D11_COMPARISON_ALWAYS;sd.MaxLOD=D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;check(d->CreateSamplerState(&sd,sampler.GetAddressOf()),"sampler");
        auto field=makeSurface(d.Get(),W/8,H/8,DXGI_FORMAT_R32G32B32A32_FLOAT);
        auto output=makeSurface(d.Get(),W,H,DXGI_FORMAT_R32_FLOAT);
        auto chromaOutput=makeSurface(d.Get(),W/2,H/2,DXGI_FORMAT_R32G32_FLOAT);
        for(int scenario=0;scenario<3;scenario++){
            std::vector<float> a(W*H),b(W*H);
            UINT seed=17;
            for(auto& v:a){seed=1664525u*seed+1013904223u;v=scenario==2?0.0f:float(seed>>16)/65535.0f;}
            for(UINT y=0;y<H;y++)for(UINT x=0;x<W;x++)b[y*W+x]=scenario==2?1.0f:a[y*W+(scenario==1?(x>=2?x-2:0):x)];
            auto prev=makeSurface(d.Get(),W,H,DXGI_FORMAT_R32_FLOAT,a.data());
            auto next=makeSurface(d.Get(),W,H,DXGI_FORMAT_R32_FLOAT,b.data());
            std::vector<float> ca(W*H/2),cbPixels(W*H/2);
            for(UINT y=0;y<H/2;y++)for(UINT x=0;x<W/2;x++){
                size_t k=(y*(W/2)+x)*2;
                ca[k]=scenario==2?0.2f:float((x*11+y*3)%19)/18;
                ca[k+1]=scenario==2?0.8f:float((x*5+y*7)%17)/16;
            }
            for(UINT y=0;y<H/2;y++)for(UINT x=0;x<W/2;x++)for(UINT c=0;c<2;c++){
                UINT from=scenario==1?(x?x-1:0):x;
                cbPixels[(y*(W/2)+x)*2+c]=scenario==2?(c?0.1f:0.9f):ca[(y*(W/2)+from)*2+c];
            }
            auto chromaA=makeSurface(d.Get(),W/2,H/2,DXGI_FORMAT_R32G32_FLOAT,ca.data());
            auto chromaB=makeSurface(d.Get(),W/2,H/2,DXGI_FORMAT_R32G32_FLOAT,cbPixels.data());
            struct Config{UINT w,h;float t,pad;} config{W,H,0.5f,0};
            ctx->UpdateSubresource(cb.Get(),0,nullptr,&config,0,0);
            ctx->CSSetConstantBuffers(0,1,cb.GetAddressOf());
            ID3D11ShaderResourceView* input[]={prev.srv.Get(),next.srv.Get(),nullptr,chromaA.srv.Get(),chromaB.srv.Get()};
            ctx->CSSetShaderResources(0,5,input);
            ctx->CSSetShader(shaders[0].Get(),nullptr,0);
            ctx->CSSetUnorderedAccessViews(0,1,field.uav.GetAddressOf(),nullptr);
            ctx->Dispatch(1,1,1);
            ID3D11UnorderedAccessView* nullUav=nullptr;
            ctx->CSSetUnorderedAccessViews(0,1,&nullUav,nullptr);
            auto motion=readback(d.Get(),ctx.Get(),field.tex.Get(),4);
            size_t m=(1*(W/8)+1)*4;
            if(scenario==2)require(motion[m+2]==0.0f,"cut block incorrectly trusted");
            else require(std::abs(motion[m]-(scenario==1?2.0f:0.0f))<0.01f &&
                         std::abs(motion[m+1])<0.01f && motion[m+2]==1.0f,"wrong central motion");
            input[2]=field.srv.Get();ctx->CSSetShaderResources(0,5,input);
            ctx->CSSetShader(shaders[1].Get(),nullptr,0);ctx->CSSetSamplers(0,1,sampler.GetAddressOf());
            ctx->CSSetUnorderedAccessViews(1,1,output.uav.GetAddressOf(),nullptr);
            // Check all phases of 2x, 3x and 4x, including endpoint fallback.
            const float phases[]={0.25f,1.0f/3,0.5f,2.0f/3,0.75f};
            for(float t:phases){
                config.t=t;ctx->UpdateSubresource(cb.Get(),0,nullptr,&config,0,0);
                ctx->CSSetShader(shaders[1].Get(),nullptr,0);
                ctx->CSSetUnorderedAccessViews(1,1,output.uav.GetAddressOf(),nullptr);
                ctx->Dispatch(W/8,H/8,1);
                ctx->CSSetUnorderedAccessViews(1,1,&nullUav,nullptr);
                auto actual=readback(d.Get(),ctx.Get(),output.tex.Get(),1);
                for(UINT y=8;y<16;y++)for(UINT x=8;x<16;x++){
                    float want;
                    if(scenario==2)want=t<0.5f?0.0f:1.0f;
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
                ctx->CSSetShader(shaders[2].Get(),nullptr,0);
                ctx->CSSetUnorderedAccessViews(2,1,chromaOutput.uav.GetAddressOf(),nullptr);
                ctx->Dispatch((W/2+7)/8,(H/2+7)/8,1);
                ctx->CSSetUnorderedAccessViews(2,1,&nullUav,nullptr);
                auto actualC=readback(d.Get(),ctx.Get(),chromaOutput.tex.Get(),2);
                for(UINT y=4;y<8;y++)for(UINT x=4;x<8;x++)for(UINT c=0;c<2;c++){
                    size_t index=(y*(W/2)+x)*2+c;
                    float want;
                    if(scenario==2)want=t<0.5f?ca[index]:cbPixels[index];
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
            ctx->ClearState();
            std::printf("Scenario %d motion, luma and chroma phase checks passed\n",scenario);
        }
        puts("D3D11 standalone planar motion estimation and interpolation passed");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
