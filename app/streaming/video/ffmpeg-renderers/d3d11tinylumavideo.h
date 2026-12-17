#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include "d3d11tinyneuralsr.h"
#include "tinylumamodel.h"

// Render-thread-owned, experimental decoder-view adapter. No CPU pixel copies.
// Caller owns CS slots 0/1, CB slot 0, UAV slot 0, and cross-device fences.
class TinyLumaVideoProcessor {
    using Compiler = decltype(&D3DCompile);
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Constants { UINT width,height; float offset,scale; };
    static_assert(sizeof(Constants)==16, "HLSL constant layout");
public:
    HRESULT initialize(ID3D11Device* device, Compiler compile) {
        if(!device||!compile||m_device)return E_INVALIDARG;
        const D3D_SHADER_MACRO plain[]={{"VIDEO_INPUT","1"},{nullptr,nullptr}};
        const D3D_SHADER_MACRO array[]={{"VIDEO_INPUT","1"},{"VIDEO_ARRAY","1"},{nullptr,nullptr}};
        for(int i=0;i<2;i++){
            Ptr<ID3DBlob> code;
            HRESULT hr=compile(kTinyLumaCompute,sizeof(kTinyLumaCompute)-1,"tiny-video",
                i?array:plain,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),nullptr);
            if(FAILED(hr))return hr;
            hr=device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,m_shader[i].GetAddressOf());
            if(FAILED(hr))return hr;
        }
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth=sizeof(kTinyLumaWeights);bd.Usage=D3D11_USAGE_IMMUTABLE;
        bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=sizeof(float);
        D3D11_SUBRESOURCE_DATA data{};data.pSysMem=kTinyLumaWeights;
        HRESULT hr=device->CreateBuffer(&bd,&data,m_weights.GetAddressOf());
        if(FAILED(hr))return hr;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format=DXGI_FORMAT_UNKNOWN;sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;sd.Buffer.NumElements=116;
        hr=device->CreateShaderResourceView(m_weights.Get(),&sd,m_weightsView.GetAddressOf());
        if(FAILED(hr))return hr;
        bd={};bd.ByteWidth=sizeof(Constants);bd.Usage=D3D11_USAGE_DEFAULT;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        hr=device->CreateBuffer(&bd,nullptr,m_constants.GetAddressOf());
        if(SUCCEEDED(hr))m_device=device;
        return hr;
    }
    ID3D11ShaderResourceView* dispatch(ID3D11DeviceContext* context, ID3D11ShaderResourceView* luma,
                                       UINT width, UINT height, bool limited) {
        if(!m_device||!context||!luma||!width||!height||width>1920||height>1080)return nullptr;
        Ptr<ID3D11Device> owner;
        context->GetDevice(owner.GetAddressOf());
        if(owner.Get()!=m_device.Get())return nullptr;
        owner.Reset();
        luma->GetDevice(owner.GetAddressOf());
        if(owner.Get()!=m_device.Get())return nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        luma->GetDesc(&view);
        if(view.Format!=DXGI_FORMAT_R8_UNORM)return nullptr;
        bool array=view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        if(array){
            if(view.Texture2DArray.MostDetailedMip!=0||view.Texture2DArray.MipLevels!=1||
               view.Texture2DArray.ArraySize!=1)return nullptr;
        }else if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D||
                 view.Texture2D.MostDetailedMip!=0||view.Texture2D.MipLevels!=1)return nullptr;
        Ptr<ID3D11Resource> resource;
        luma->GetResource(resource.GetAddressOf());
        Ptr<ID3D11Texture2D> tex;
        if(FAILED(resource.As(&tex)))return nullptr;
        D3D11_TEXTURE2D_DESC desc{};tex->GetDesc(&desc);
        if(width>desc.Width||height>desc.Height||desc.SampleDesc.Count!=1||
           (desc.Format!=DXGI_FORMAT_R8_UNORM&&desc.Format!=DXGI_FORMAT_NV12))return nullptr;
        if(!ensureOutput(width,height))return nullptr;
        Constants cb{width,height,limited?16.0f/255:0.0f,limited?219.0f/255:1.0f};
        if(!m_hasConstants||width!=m_last.width||height!=m_last.height||cb.offset!=m_last.offset){
            context->UpdateSubresource(m_constants.Get(),0,nullptr,&cb,0,0);
            m_last=cb;m_hasConstants=true;
        }
        ID3D11ShaderResourceView* sources[]={luma,m_weightsView.Get()};
        ID3D11UnorderedAccessView* targets[]={m_outputUav.Get()};
        context->CSSetShader(m_shader[array?1:0].Get(),nullptr,0);
        context->CSSetShaderResources(0,2,sources);
        context->CSSetConstantBuffers(0,1,m_constants.GetAddressOf());
        context->CSSetUnorderedAccessViews(0,1,targets,nullptr);
        context->Dispatch((width+7)/8,(height+7)/8,1);
        ID3D11ShaderResourceView* noSources[]={nullptr,nullptr};
        ID3D11UnorderedAccessView* noTargets[]={nullptr};
        ID3D11Buffer* noConstants[]={nullptr};
        context->CSSetShaderResources(0,2,noSources);
        context->CSSetUnorderedAccessViews(0,1,noTargets,nullptr);
        context->CSSetConstantBuffers(0,1,noConstants);
        context->CSSetShader(nullptr,nullptr,0);
        return m_outputView.Get();
    }
private:
    bool ensureOutput(UINT w,UINT h) {
        if(m_outputView&&w==m_width&&h==m_height)return true;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w*2;desc.Height=h*2;desc.MipLevels=1;desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R32_FLOAT;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        Ptr<ID3D11Texture2D> output;
        Ptr<ID3D11ShaderResourceView> srv;
        Ptr<ID3D11UnorderedAccessView> uav;
        if(FAILED(m_device->CreateTexture2D(&desc,nullptr,output.GetAddressOf()))||
           FAILED(m_device->CreateShaderResourceView(output.Get(),nullptr,srv.GetAddressOf()))||
           FAILED(m_device->CreateUnorderedAccessView(output.Get(),nullptr,uav.GetAddressOf())))return false;
        m_output=output;m_outputView=srv;m_outputUav=uav;m_width=w;m_height=h;
        return true;
    }
    Ptr<ID3D11Device> m_device;
    Ptr<ID3D11ComputeShader> m_shader[2];
    Ptr<ID3D11Buffer> m_weights,m_constants;
    Ptr<ID3D11ShaderResourceView> m_weightsView,m_outputView;
    Ptr<ID3D11UnorderedAccessView> m_outputUav;
    Ptr<ID3D11Texture2D> m_output;
    Constants m_last{};
    bool m_hasConstants=false;
    UINT m_width=0,m_height=0;
};
