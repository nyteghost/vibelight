#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <utility>
#include "d3d11frameinterpolation.h"

// Standalone, render-thread-owned processor. Caller owns immediate-context
// compute slots and guarantees immutable source contents and GPU ordering.
class FrameGenerationProcessor {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Surface {
        Ptr<ID3D11Texture2D> texture;
        Ptr<ID3D11ShaderResourceView> srv;
        Ptr<ID3D11UnorderedAccessView> uav;
    };
    struct Config { UINT w,h; float phase,pad; };
    static_assert(sizeof(Config)==16,"constant layout");
public:
    struct Input { ID3D11ShaderResourceView* luma; ID3D11ShaderResourceView* chroma; };
    struct Output { ID3D11ShaderResourceView* luma=nullptr; ID3D11ShaderResourceView* chroma=nullptr; };
    HRESULT initialize(ID3D11Device* d,decltype(&D3DCompile) compile,bool pruneSearch=false){
        if(!d||!compile||m_device)return E_INVALIDARG;
        Ptr<ID3D11ComputeShader> shaders[4];
        const char* names[]={"estimate","classifyScene","interpolate","interpolateChroma"};
        const D3D_SHADER_MACRO prune[]={{"PRUNE_MOTION_SEARCH","1"},{nullptr,nullptr}};
        for(int i=0;i<4;i++){
            Ptr<ID3DBlob> code;
            HRESULT hr=compile(kFrameInterpolationCompute,sizeof(kFrameInterpolationCompute)-1,
                "framegen",i==0&&pruneSearch?prune:nullptr,nullptr,names[i],"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),nullptr);
            if(FAILED(hr))return hr;
            hr=d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,shaders[i].GetAddressOf());
            if(FAILED(hr))return hr;
        }
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=sizeof(Config);desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        Ptr<ID3D11Buffer> cb;
        HRESULT hr=d->CreateBuffer(&desc,nullptr,cb.GetAddressOf());
        if(FAILED(hr))return hr;
        for(int i=0;i<4;i++)m_shaders[i]=std::move(shaders[i]);
        m_cb=std::move(cb);m_device=d;return S_OK;
    }
    void invalidate(){
        m_valid=false;
        for(auto& v:m_inputs)v.Reset();
        m_context.Reset();
    }
    bool beginPair(ID3D11DeviceContext* ctx,Input a,Input b,UINT w,UINT h){
        invalidate();
        if(!m_device||!ctx||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
           !w||!h||w>1280||h>720||!sameDevice(ctx))return false;
        if(!validView(a.luma,w,h,DXGI_FORMAT_R32_FLOAT)||
           !validView(b.luma,w,h,DXGI_FORMAT_R32_FLOAT)||
           !validView(a.chroma,(w+1)/2,(h+1)/2,DXGI_FORMAT_R32G32_FLOAT)||
           !validView(b.chroma,(w+1)/2,(h+1)/2,DXGI_FORMAT_R32G32_FLOAT))return false;
        if(!ensure(w,h))return false;
        // Reject source/output aliasing: an output from this processor cannot
        // also be a retained input for a subsequent pair.
        if(aliasesOutput(a.luma)||aliasesOutput(b.luma)||
           aliasesOutput(a.chroma)||aliasesOutput(b.chroma))return false;
        m_inputs[0]=a.luma;m_inputs[1]=b.luma;m_inputs[2]=a.chroma;m_inputs[3]=b.chroma;
        m_context=ctx;
        Config cb{w,h,0,0};ctx->UpdateSubresource(m_cb.Get(),0,nullptr,&cb,0,0);
        ctx->CSSetConstantBuffers(0,1,m_cb.GetAddressOf());
        ID3D11ShaderResourceView* sources[]={a.luma,b.luma,nullptr,a.chroma,b.chroma,nullptr};
        ctx->CSSetShaderResources(0,6,sources);
        ctx->CSSetShader(m_shaders[0].Get(),nullptr,0);
        ctx->CSSetUnorderedAccessViews(0,1,m_motion.uav.GetAddressOf(),nullptr);
        ctx->Dispatch(((w+7)/8+7)/8,((h+7)/8+7)/8,1);
        ID3D11UnorderedAccessView* none=nullptr;
        ctx->CSSetUnorderedAccessViews(0,1,&none,nullptr);
        sources[2]=m_motion.srv.Get();ctx->CSSetShaderResources(0,6,sources);
        ctx->CSSetShader(m_shaders[1].Get(),nullptr,0);
        ctx->CSSetUnorderedAccessViews(3,1,m_scene.uav.GetAddressOf(),nullptr);
        ctx->Dispatch(1,1,1);
        clear(ctx);
        m_valid=true;return true;
    }
    Output render(ID3D11DeviceContext* ctx,float phase){
        if(!m_valid||ctx!=m_context.Get()||!std::isfinite(phase)||phase<=0||phase>=1)return {};
        Config cb{m_w,m_h,phase,0};ctx->UpdateSubresource(m_cb.Get(),0,nullptr,&cb,0,0);
        ctx->CSSetConstantBuffers(0,1,m_cb.GetAddressOf());
        ID3D11ShaderResourceView* sources[]={m_inputs[0].Get(),m_inputs[1].Get(),m_motion.srv.Get(),
            m_inputs[2].Get(),m_inputs[3].Get(),m_scene.srv.Get()};
        ctx->CSSetShaderResources(0,6,sources);
        ctx->CSSetShader(m_shaders[2].Get(),nullptr,0);
        ctx->CSSetUnorderedAccessViews(1,1,m_luma.uav.GetAddressOf(),nullptr);
        ctx->Dispatch((m_w+7)/8,(m_h+7)/8,1);
        ctx->CSSetShader(m_shaders[3].Get(),nullptr,0);
        ctx->CSSetUnorderedAccessViews(2,1,m_chroma.uav.GetAddressOf(),nullptr);
        ctx->Dispatch(((m_w+1)/2+7)/8,((m_h+1)/2+7)/8,1);
        clear(ctx);
        return {m_luma.srv.Get(),m_chroma.srv.Get()};
    }
    ID3D11ShaderResourceView* motionView() const {return m_valid?m_motion.srv.Get():nullptr;}
    ID3D11ShaderResourceView* sceneView() const {return m_valid?m_scene.srv.Get():nullptr;}
private:
    bool sameDevice(ID3D11DeviceChild* child) const {
        Ptr<ID3D11Device> d;child->GetDevice(d.GetAddressOf());return d.Get()==m_device.Get();
    }
    bool validView(ID3D11ShaderResourceView* view,UINT w,UINT h,DXGI_FORMAT fmt) const {
        if(!view||!sameDevice(view))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
        if(vd.Format!=fmt||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
           vd.Texture2D.MostDetailedMip!=0||vd.Texture2D.MipLevels!=1)return false;
        Ptr<ID3D11Resource> r;view->GetResource(r.GetAddressOf());
        Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
        D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        return td.Width==w&&td.Height==h&&td.ArraySize==1&&td.SampleDesc.Count==1;
    }
    bool aliasesOutput(ID3D11ShaderResourceView* view) const {
        Ptr<ID3D11Resource> r;view->GetResource(r.GetAddressOf());
        return r.Get()==m_luma.texture.Get()||r.Get()==m_chroma.texture.Get();
    }
    static void clear(ID3D11DeviceContext* ctx){
        ID3D11ShaderResourceView* sources[6]={};
        ID3D11UnorderedAccessView* outputs[4]={};
        ID3D11Buffer* constants[1]={};
        ctx->CSSetUnorderedAccessViews(0,4,outputs,nullptr);
        ctx->CSSetShaderResources(0,6,sources);
        ctx->CSSetConstantBuffers(0,1,constants);
        ctx->CSSetShader(nullptr,nullptr,0);
    }
    bool make(UINT w,UINT h,DXGI_FORMAT fmt,Surface& s){
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=1;d.ArraySize=1;d.Format=fmt;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(m_device->CreateTexture2D(&d,nullptr,s.texture.GetAddressOf()))&&
            SUCCEEDED(m_device->CreateShaderResourceView(s.texture.Get(),nullptr,s.srv.GetAddressOf()))&&
            SUCCEEDED(m_device->CreateUnorderedAccessView(s.texture.Get(),nullptr,s.uav.GetAddressOf()));
    }
    bool ensure(UINT w,UINT h){
        if(m_w==w&&m_h==h&&m_luma.srv)return true;
        Surface motion,scene,luma,chroma;
        if(!make((w+7)/8,(h+7)/8,DXGI_FORMAT_R32G32B32A32_FLOAT,motion)||
           !make(1,1,DXGI_FORMAT_R32_FLOAT,scene)||
           !make(w,h,DXGI_FORMAT_R32_FLOAT,luma)||
           !make((w+1)/2,(h+1)/2,DXGI_FORMAT_R32G32_FLOAT,chroma))return false;
        m_motion=std::move(motion);m_scene=std::move(scene);m_luma=std::move(luma);m_chroma=std::move(chroma);
        m_w=w;m_h=h;return true;
    }
    Ptr<ID3D11Device> m_device;
    Ptr<ID3D11DeviceContext> m_context;
    Ptr<ID3D11ComputeShader> m_shaders[4];
    Ptr<ID3D11Buffer> m_cb;
    Ptr<ID3D11ShaderResourceView> m_inputs[4];
    Surface m_motion,m_scene,m_luma,m_chroma;
    UINT m_w=0,m_h=0;
    bool m_valid=false;
};
