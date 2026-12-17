#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <utility>

// Standalone generated-frame draw path. Owns IA, VS, PS, RS, OM state on
// the supplied immediate context. Caller restores its normal pipeline state,
// handles overlays, presentation deadlines, swapchain lifetime and feedback.
// Inputs are active-sized normalized code-value planes, centered 4:2:0 SDR.
inline constexpr char kGeneratedVideoDraw[] = R"HLSL(
Texture2D<float> luma:register(t0);
Texture2D<float2> chroma:register(t1);
SamplerState linearClamp:register(s0);
cbuffer Color:register(b0){float yOffset,yScale,uvOffset,uvScale;};
struct Varying {float4 pos:SV_POSITION;float2 uv:TEXCOORD0;};
Varying vsMain(uint id:SV_VertexID){
    Varying o;float2 p=float2((id<<1)&2,id&2);
    o.pos=float4(p*float2(2,-2)+float2(-1,1),0,1);
    o.uv=p;return o;
}
float4 psMain(Varying input):SV_TARGET{
    float y=(luma.Sample(linearClamp,input.uv)-yOffset)*yScale;
    float2 c=(chroma.Sample(linearClamp,input.uv)-uvOffset)*uvScale;
    return float4(saturate(float3(y+1.5748*c.y,y-0.187324*c.x-0.468124*c.y,y+1.8556*c.x)),1);
}
)HLSL";
class GeneratedVideoDraw {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Color {float yOffset,yScale,uvOffset,uvScale;};
public:
    HRESULT initialize(ID3D11Device* d,decltype(&D3DCompile) compile){
        if(!d||!compile||m_device)return E_INVALIDARG;
        Ptr<ID3DBlob> vs,ps;
        HRESULT hr=compile(kGeneratedVideoDraw,sizeof(kGeneratedVideoDraw)-1,"generatedDraw",
            nullptr,nullptr,"vsMain","vs_5_0",0,0,vs.GetAddressOf(),nullptr);
        if(FAILED(hr))return hr;
        hr=compile(kGeneratedVideoDraw,sizeof(kGeneratedVideoDraw)-1,"generatedDraw",
            nullptr,nullptr,"psMain","ps_5_0",0,0,ps.GetAddressOf(),nullptr);
        if(FAILED(hr))return hr;
        Ptr<ID3D11VertexShader> v;Ptr<ID3D11PixelShader> p;
        hr=d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,v.GetAddressOf());
        if(FAILED(hr))return hr;
        hr=d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,p.GetAddressOf());
        if(FAILED(hr))return hr;
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxAnisotropy=1;sd.ComparisonFunc=D3D11_COMPARISON_ALWAYS;sd.MaxLOD=D3D11_FLOAT32_MAX;
        Ptr<ID3D11SamplerState> sampler;
        hr=d->CreateSamplerState(&sd,sampler.GetAddressOf());if(FAILED(hr))return hr;
        D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
        Ptr<ID3D11RasterizerState> raster;
        hr=d->CreateRasterizerState(&rd,raster.GetAddressOf());if(FAILED(hr))return hr;
        D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Color);bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        const Color colors[2]={{0,1,128.0f/255,1},{16.0f/255,255.0f/219,128.0f/255,255.0f/224}};
        Ptr<ID3D11Buffer> cb[2];
        for(int i=0;i<2;i++){
            D3D11_SUBRESOURCE_DATA data{};data.pSysMem=&colors[i];
            hr=d->CreateBuffer(&bd,&data,cb[i].GetAddressOf());if(FAILED(hr))return hr;
        }
        m_vs=std::move(v);m_ps=std::move(p);m_sampler=std::move(sampler);m_raster=std::move(raster);
        for(int i=0;i<2;i++)m_color[i]=std::move(cb[i]);
        m_device=d;return S_OK;
    }
    // Explicit BT.709 SDR gate. Never infer matrix or chroma siting.
    bool draw(ID3D11DeviceContext* ctx,ID3D11RenderTargetView* target,
              ID3D11ShaderResourceView* y,ID3D11ShaderResourceView* uv,
              UINT w,UINT h,bool limited,bool bt709CenteredSdr){
        if(!m_device||!ctx||!target||!bt709CenteredSdr||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE||
           !sameDevice(ctx)||!sameDevice(target)||!w||!h||w>1280||h>720||w%2||h%2)return false;
        if(!plane(y,w,h,DXGI_FORMAT_R32_FLOAT)||!plane(uv,w/2,h/2,DXGI_FORMAT_R32G32_FLOAT))return false;
        D3D11_RENDER_TARGET_VIEW_DESC vd{};target->GetDesc(&vd);
        if(vd.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D||vd.Texture2D.MipSlice!=0||
           (vd.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&vd.Format!=DXGI_FORMAT_B8G8R8A8_UNORM&&
            vd.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT))return false;
        Ptr<ID3D11Resource> resource;target->GetResource(resource.GetAddressOf());
        Ptr<ID3D11Texture2D> tex;if(FAILED(resource.As(&tex)))return false;
        D3D11_TEXTURE2D_DESC td{};tex->GetDesc(&td);
        if(!td.Width||!td.Height||td.ArraySize!=1||td.SampleDesc.Count!=1)return false;
        // Whole-target clear makes letterboxing deterministic; viewport
        // preserves aspect ratio without sampling alignment padding.
        float dw=float(td.Width),dh=float(td.Height);
        if(dw*float(h)>dh*float(w))dw=dh*float(w)/float(h);
        else dh=dw*float(h)/float(w);
        D3D11_VIEWPORT vp{(float(td.Width)-dw)*0.5f,(float(td.Height)-dh)*0.5f,dw,dh,0,1};
        const float black[]={0,0,0,1};
        ctx->ClearRenderTargetView(target,black);
        ctx->OMSetRenderTargets(1,&target,nullptr);
        ctx->OMSetBlendState(nullptr,nullptr,0xffffffff);
        ctx->OMSetDepthStencilState(nullptr,0);
        ctx->RSSetState(m_raster.Get());ctx->RSSetViewports(1,&vp);
        ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vs.Get(),nullptr,0);
        ctx->HSSetShader(nullptr,nullptr,0);ctx->DSSetShader(nullptr,nullptr,0);ctx->GSSetShader(nullptr,nullptr,0);
        ctx->PSSetShader(m_ps.Get(),nullptr,0);
        ctx->PSSetConstantBuffers(0,1,m_color[limited?1:0].GetAddressOf());
        ctx->PSSetSamplers(0,1,m_sampler.GetAddressOf());
        ID3D11ShaderResourceView* sources[]={y,uv};ctx->PSSetShaderResources(0,2,sources);
        ctx->Draw(3,0);
        ID3D11ShaderResourceView* empty[2]={};ctx->PSSetShaderResources(0,2,empty);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        return true;
    }
private:
    bool sameDevice(ID3D11DeviceChild* child)const{
        if(!child)return false;Ptr<ID3D11Device> d;child->GetDevice(d.GetAddressOf());return d.Get()==m_device.Get();
    }
    bool plane(ID3D11ShaderResourceView* view,UINT w,UINT h,DXGI_FORMAT fmt)const{
        if(!sameDevice(view))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};view->GetDesc(&vd);
        if(vd.Format!=fmt||vd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
           vd.Texture2D.MostDetailedMip!=0||vd.Texture2D.MipLevels!=1)return false;
        Ptr<ID3D11Resource> r;view->GetResource(r.GetAddressOf());
        Ptr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
        D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
        return td.Width==w&&td.Height==h&&td.ArraySize==1&&td.SampleDesc.Count==1;
    }
    Ptr<ID3D11Device> m_device;
    Ptr<ID3D11VertexShader> m_vs;Ptr<ID3D11PixelShader> m_ps;
    Ptr<ID3D11SamplerState> m_sampler;Ptr<ID3D11RasterizerState> m_raster;
    Ptr<ID3D11Buffer> m_color[2];
};
