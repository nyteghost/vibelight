#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone GPU-only snapshot of active 8-bit 4:2:0 decoder planes.
// One instance per retained source frame; use distinct instances for a pair.
// Caller owns CS bindings and guarantees decode completion and later reuse.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <utility>

inline constexpr char kFrameSnapshotShader[] = R"HLSL(
#ifdef ARRAY_INPUT
Texture2DArray<float> sourceY:register(t0);
Texture2DArray<float2> sourceUV:register(t1);
#else
Texture2D<float> sourceY:register(t0);
Texture2D<float2> sourceUV:register(t1);
#endif
RWTexture2D<float> targetY:register(u0);
RWTexture2D<float2> targetUV:register(u1);
cbuffer Size:register(b0){uint w,h;uint2 pad;};
[numthreads(8,8,1)]
void main(uint3 id:SV_DispatchThreadID){
    if(id.x<w&&id.y<h){
#ifdef ARRAY_INPUT
        targetY[id.xy]=sourceY.Load(int4(id.xy,0,0));
#else
        targetY[id.xy]=sourceY.Load(int3(id.xy,0));
#endif
    }
    if(id.x<(w+1)/2&&id.y<(h+1)/2){
#ifdef ARRAY_INPUT
        targetUV[id.xy]=sourceUV.Load(int4(id.xy,0,0));
#else
        targetUV[id.xy]=sourceUV.Load(int3(id.xy,0));
#endif
    }
}
)HLSL";

class FrameDecoderSnapshot {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Plane { Ptr<ID3D11Texture2D> texture; Ptr<ID3D11ShaderResourceView> srv; Ptr<ID3D11UnorderedAccessView> uav; };
public:
    struct Views { ID3D11ShaderResourceView* luma=nullptr; ID3D11ShaderResourceView* chroma=nullptr; };
    HRESULT initialize(ID3D11Device* d,decltype(&D3DCompile) compile) {
        if(!d||!compile||m_device)return E_INVALIDARG;
        Ptr<ID3D11ComputeShader> shaders[2];
        const D3D_SHADER_MACRO macros[]={{"ARRAY_INPUT","1"},{nullptr,nullptr}};
        for(int i=0;i<2;i++){
            Ptr<ID3DBlob> code;
            HRESULT hr=compile(kFrameSnapshotShader,sizeof(kFrameSnapshotShader)-1,"snapshot",
                i?macros:nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),nullptr);
            if(FAILED(hr))return hr;
            hr=d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,shaders[i].GetAddressOf());
            if(FAILED(hr))return hr;
        }
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=16;bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Ptr<ID3D11Buffer> cb;
        HRESULT hr=d->CreateBuffer(&bd,nullptr,cb.GetAddressOf());
        if(FAILED(hr))return hr;
        for(int i=0;i<2;i++)m_shader[i]=std::move(shaders[i]);
        m_cb=std::move(cb);m_device=d;return S_OK;
    }
    Views capture(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* y,ID3D11ShaderResourceView* uv,UINT w,UINT h) {
        m_valid=false;
        if(!m_device||!ctx||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||!sameDevice(ctx)||
           !w||!h||w>1280||h>720||w%2||h%2)return {};
        ViewInfo a{},b{};
        if(!describe(y,DXGI_FORMAT_R8_UNORM,w,h,a)||
           !describe(uv,DXGI_FORMAT_R8G8_UNORM,w/2,h/2,b)||a.array!=b.array||a.slice!=b.slice)return {};
        // NV12 uses the same underlying resource for both plane views. Do
        // not mix slices or combine unrelated NV12 and planar resources.
        if(a.nv12!=b.nv12||(a.nv12&&a.resource.Get()!=b.resource.Get()))return {};
        if(!a.nv12 && (a.width!=b.width*2||a.height!=b.height*2))return {};
        if(!ensure(w,h))return {};
        UINT constants[]={w,h,0,0};ctx->UpdateSubresource(m_cb.Get(),0,nullptr,constants,0,0);
        ID3D11ShaderResourceView* inputs[]={y,uv};
        ID3D11UnorderedAccessView* outputs[]={m_y.uav.Get(),m_uv.uav.Get()};
        ctx->CSSetShader(m_shader[a.array?1:0].Get(),nullptr,0);
        ctx->CSSetConstantBuffers(0,1,m_cb.GetAddressOf());
        ctx->CSSetShaderResources(0,2,inputs);
        ctx->CSSetUnorderedAccessViews(0,2,outputs,nullptr);
        ctx->Dispatch((w+7)/8,(h+7)/8,1);
        ID3D11ShaderResourceView* noInputs[2]={};
        ID3D11UnorderedAccessView* noOutputs[2]={};
        ID3D11Buffer* noConstants=nullptr;
        ctx->CSSetUnorderedAccessViews(0,2,noOutputs,nullptr);
        ctx->CSSetShaderResources(0,2,noInputs);
        ctx->CSSetConstantBuffers(0,1,&noConstants);
        ctx->CSSetShader(nullptr,nullptr,0);
        m_valid=true;return views();
    }
    void invalidate(){m_valid=false;}
    Views views() const {return m_valid?Views{m_y.srv.Get(),m_uv.srv.Get()}:Views{};}
private:
    struct ViewInfo {Ptr<ID3D11Resource> resource;UINT width=0,height=0,slice=0;bool array=false,nv12=false;};
    bool sameDevice(ID3D11DeviceChild* child)const{
        Ptr<ID3D11Device> d;child->GetDevice(d.GetAddressOf());return d.Get()==m_device.Get();
    }
    bool describe(ID3D11ShaderResourceView* v,DXGI_FORMAT fmt,UINT w,UINT h,ViewInfo& out)const{
        if(!v||!sameDevice(v))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};v->GetDesc(&vd);
        if(vd.Format!=fmt)return false;
        out.array=vd.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        if(out.array){
            if(vd.Texture2DArray.MostDetailedMip!=0||vd.Texture2DArray.MipLevels!=1||vd.Texture2DArray.ArraySize!=1)return false;
            out.slice=vd.Texture2DArray.FirstArraySlice;
        }else if(vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||vd.Texture2D.MostDetailedMip!=0||vd.Texture2D.MipLevels!=1)return false;
        v->GetResource(out.resource.GetAddressOf());
        Ptr<ID3D11Texture2D> t;if(FAILED(out.resource.As(&t)))return false;
        D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        out.nv12=td.Format==DXGI_FORMAT_NV12;
        if(td.SampleDesc.Count!=1||out.slice>=td.ArraySize||(!out.nv12&&td.Format!=fmt))return false;
        if(out.nv12&&(td.Width%2||td.Height%2))return false;
        UINT div=out.nv12&&fmt==DXGI_FORMAT_R8G8_UNORM?2:1;
        out.width=td.Width/div;out.height=td.Height/div;
        return w<=out.width&&h<=out.height;
    }
    bool make(UINT w,UINT h,DXGI_FORMAT fmt,Plane& p){
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=1;td.ArraySize=1;td.Format=fmt;
        td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(m_device->CreateTexture2D(&td,nullptr,p.texture.GetAddressOf()))&&
            SUCCEEDED(m_device->CreateShaderResourceView(p.texture.Get(),nullptr,p.srv.GetAddressOf()))&&
            SUCCEEDED(m_device->CreateUnorderedAccessView(p.texture.Get(),nullptr,p.uav.GetAddressOf()));
    }
    bool ensure(UINT w,UINT h){
        if(w==m_w&&h==m_h&&m_y.srv)return true;
        Plane y,uv;
        if(!make(w,h,DXGI_FORMAT_R32_FLOAT,y)||!make(w/2,h/2,DXGI_FORMAT_R32G32_FLOAT,uv))return false;
        m_y=std::move(y);m_uv=std::move(uv);m_w=w;m_h=h;return true;
    }
    Ptr<ID3D11Device> m_device;
    Ptr<ID3D11ComputeShader> m_shader[2];
    Ptr<ID3D11Buffer> m_cb;
    Plane m_y,m_uv;
    UINT m_w=0,m_h=0;bool m_valid=false;
};
