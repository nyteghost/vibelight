#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11_1.h>
#include <wrl/client.h>
#include <utility>

// Render-thread-only D3D11.1 state isolation. No device/decoder locking:
// caller must own the immediate context and swapchain for the whole scope.
// Restores pipeline bindings, not resource contents, GPU ordering, native
// presentation identity or swapchain state. Do not nest a scope.
class GeneratedContextState {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
public:
    HRESULT initialize(ID3D11Device* device,ID3D11DeviceContext* context){
        if(m_context||!device||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return E_INVALIDARG;
        Ptr<ID3D11Device> owner;context->GetDevice(owner.GetAddressOf());
        if(owner.Get()!=device)return E_INVALIDARG;
        Ptr<ID3D11Device1> d;Ptr<ID3D11DeviceContext1> c;
        HRESULT hr=device->QueryInterface(IID_PPV_ARGS(d.GetAddressOf()));if(FAILED(hr))return hr;
        hr=context->QueryInterface(IID_PPV_ARGS(c.GetAddressOf()));if(FAILED(hr))return hr;
        const auto level=device->GetFeatureLevel();
        Ptr<ID3DDeviceContextState> isolated;
        hr=d->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,
            __uuidof(ID3D11Device),nullptr,isolated.GetAddressOf());
        if(FAILED(hr))return hr;
        m_context=std::move(c);m_isolated=std::move(isolated);return S_OK;
    }
    class Scope {
    public:
        explicit Scope(GeneratedContextState& owner):m_owner(owner){
            if(!owner.m_context||owner.m_active)return;
            owner.m_context->SwapDeviceContextState(owner.m_isolated.Get(),m_saved.GetAddressOf());
            owner.m_active=true;m_valid=true;
            // Start from clean state each time, including stale SRVs.
            owner.m_context->ClearState();
        }
        ~Scope(){
            if(!m_valid)return;
            // Clear generated bindings before restoring normal state. This
            // avoids retaining temporary back buffers in the isolated state.
            m_owner.m_context->ClearState();
            Microsoft::WRL::ComPtr<ID3DDeviceContextState> isolated;
            m_owner.m_context->SwapDeviceContextState(m_saved.Get(),isolated.GetAddressOf());
            m_owner.m_isolated=std::move(isolated);m_owner.m_active=false;
        }
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        explicit operator bool()const{return m_valid;}
    private:
        GeneratedContextState& m_owner;
        Ptr<ID3DDeviceContextState> m_saved;
        bool m_valid=false;
    };
    bool matches(ID3D11DeviceContext* ctx)const{
        if(!ctx||!m_context)return false;
        Ptr<ID3D11DeviceContext1> c;
        return SUCCEEDED(ctx->QueryInterface(IID_PPV_ARGS(c.GetAddressOf())))&&c.Get()==m_context.Get();
    }
private:
    Ptr<ID3D11DeviceContext1> m_context;
    Ptr<ID3DDeviceContextState> m_isolated;
    bool m_active=false;
};
