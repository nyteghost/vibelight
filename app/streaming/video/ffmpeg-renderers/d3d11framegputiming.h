#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <utility>
#include "streaming/video/framegenerationbudget.h"

// Standalone render-thread-owned query ring. No Flush, sleep, spin, readback
// or reuse of a pending query. Caller owns the immediate context and brackets
// one kind of work at a time. Disjoint timestamps are not measurements.
class FrameGpuTiming {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    using Sample=vibelight::framegen::WorkSample;
    using Kind=vibelight::framegen::WorkKind;
    struct Slot {
        Ptr<ID3D11Query> disjoint,first,last;
        Sample sample{};
        bool pending=false;
    };
public:
    HRESULT initialize(ID3D11Device* device,ID3D11DeviceContext* ctx){
        if(m_context||!device||!ctx||ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return E_INVALIDARG;
        Ptr<ID3D11Device> owner;ctx->GetDevice(owner.GetAddressOf());
        if(owner.Get()!=device)return E_INVALIDARG;
        std::array<Slot,8> newQueries{};
        for(auto& s:newQueries){
            D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
            HRESULT hr=device->CreateQuery(&q,s.disjoint.GetAddressOf());if(FAILED(hr))return hr;
            q.Query=D3D11_QUERY_TIMESTAMP;
            hr=device->CreateQuery(&q,s.first.GetAddressOf());if(FAILED(hr))return hr;
            hr=device->CreateQuery(&q,s.last.GetAddressOf());if(FAILED(hr))return hr;
        }
        m_slots=std::move(newQueries);m_context=ctx;return S_OK;
    }
    bool begin(Kind kind,uint64_t generation,uint64_t submittedUs){
        if(!m_context||m_active>=0||m_failed||!generation||!submittedUs)return false;
        for(unsigned i=0;i<m_slots.size();i++){
            auto& s=m_slots[i];
            if(s.pending)continue;
            s.sample={kind,generation,submittedUs,0};
            m_context->Begin(s.disjoint.Get());m_context->End(s.first.Get());
            m_active=int(i);return true;
        }
        ++m_saturated;return false;
    }
    bool end(){
        if(m_active<0)return false;
        auto& s=m_slots[unsigned(m_active)];
        m_context->End(s.last.Get());m_context->End(s.disjoint.Get());
        s.pending=true;m_active=-1;return true;
    }
    // A bounded scan (at most eight slots). Pending results stay in flight.
    // Callback runs only on valid complete data. Caller filters generation
    // and age using WorkBudget; a late result cannot seed a new generation.
    template<class Fn> void poll(Fn&& accept){
        if(!m_context||m_failed)return;
        for(auto& s:m_slots){
            if(!s.pending)continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            UINT64 first=0,last=0;
            HRESULT hr=m_context->GetData(s.disjoint.Get(),&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)continue;
            if(FAILED(hr)){m_failed=true;return;}
            hr=m_context->GetData(s.first.Get(),&first,sizeof(first),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)continue;
            if(FAILED(hr)){m_failed=true;return;}
            hr=m_context->GetData(s.last.Get(),&last,sizeof(last),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)continue;
            if(FAILED(hr)){m_failed=true;return;}
            s.pending=false;
            if(d.Disjoint||!d.Frequency||last<=first){++m_rejected;continue;}
            const double us=double(last-first)*1000000.0/double(d.Frequency);
            if(!std::isfinite(us)||us<=0||us>10000000){++m_rejected;continue;}
            s.sample.durationUs=uint64_t(std::ceil(us));accept(s.sample);
        }
    }
    bool failed()const{return m_failed;}
    uint64_t saturated()const{return m_saturated;}
    uint64_t rejected()const{return m_rejected;}
private:
    Ptr<ID3D11DeviceContext> m_context;
    std::array<Slot,8> m_slots{};
    int m_active=-1;
    bool m_failed=false;
    uint64_t m_saturated=0,m_rejected=0;
};
