#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <dxgi1_2.h>
#include "d3d11framegenerationpipeline.h"
#include "d3d11generatedvideodraw.h"
#include "d3d11generatedcontextstate.h"

// Isolated DXGI submission adapter. Owner serializes swapchain access,
// ensures a dedicated/restored render context, and provides monotonic
// deadlines. Never use on a production swapchain until the owner has a
// separate synthetic scheduling/feedback contract. No wait or retry loop.
class GeneratedDxgiPresenter {
public:
    using Pipeline=FrameGenerationPipeline;
    using Result=Pipeline::Controller::Result;
    struct Deadline {
        uint64_t nowUs=0,realDeadlineUs=0,guardUs=0;
        bool realDue=true;
    };
    enum class Status { Idle, Wake, Rejected, Accepted, Busy, NonDisplay, Error };
    struct Feedback {Status status=Status::Idle;uint64_t wakeUs=0,token=0;HRESULT hr=S_OK;};

    HRESULT initialize(ID3D11Device* d,ID3D11DeviceContext* ctx,decltype(&D3DCompile) compile){
        HRESULT hr=m_state.initialize(d,ctx);if(FAILED(hr))return hr;
        return m_draw.initialize(d,compile);
    }
    static Status classify(HRESULT hr){
        if(hr==S_OK)return Status::Accepted;
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return Status::Busy;
        if(SUCCEEDED(hr))return Status::NonDisplay;
        return Status::Error;
    }
    template<class DeadlineProvider>
    Feedback tick(Pipeline& pipeline,ID3D11DeviceContext* ctx,IDXGISwapChain1* chain,
                  UINT w,UINT h,bool limited,bool bt709CenteredSdr,
                  uint64_t slackUs,DeadlineProvider&& deadline){
        if(!ctx||!chain||!bt709CenteredSdr||!m_state.matches(ctx))return {Status::Rejected};
        DXGI_SWAP_CHAIN_DESC1 desc{};
        HRESULT hr=chain->GetDesc1(&desc);
        if(FAILED(hr))return {Status::Error,0,0,hr};
        if((desc.SwapEffect!=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL&&
            desc.SwapEffect!=DXGI_SWAP_EFFECT_FLIP_DISCARD)||
           desc.SampleDesc.Count!=1||
           (desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM&&desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM))
            return {Status::Rejected};
        auto before=deadline();
        if(!before.nowUs||!before.realDeadlineUs||!before.guardUs||before.realDue){
            pipeline.cancelPair();return {Status::Rejected};
        }
        GeneratedContextState::Scope isolated(m_state);
        if(!isolated)return {Status::Rejected};
        auto p=pipeline.prepare(before.nowUs,slackUs,before.realDeadlineUs,before.guardUs,false);
        if(!p.ticket.token)return {p.wakeUs?Status::Wake:Status::Idle,p.wakeUs};
        auto token=p.ticket.token;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> buffer;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        ctx->GetDevice(device.GetAddressOf());
        hr=chain->GetBuffer(0,IID_PPV_ARGS(buffer.GetAddressOf()));
        if(SUCCEEDED(hr))hr=device->CreateRenderTargetView(buffer.Get(),nullptr,target.GetAddressOf());
        if(FAILED(hr)||!m_draw.draw(ctx,target.Get(),p.views.luma,p.views.chroma,w,h,limited,bt709CenteredSdr)){
            pipeline.finish(token,Result::Failed);
            pipeline.cancelPair();return {Status::Error,0,token,FAILED(hr)?hr:E_FAIL};
        }
        // No stale back-buffer reference retained across a resize or Present.
        target.Reset();buffer.Reset();
        auto after=deadline();
        if(after.nowUs<before.nowUs||!after.nowUs){
            pipeline.cancelPair();return {Status::Rejected,0,token};
        }
        if(!pipeline.authorize(token,after.nowUs,after.realDeadlineUs,after.guardUs,after.realDue))
            return {Status::Rejected,0,token};
        // Actual DXGI submission. DO_NOT_WAIT requests no queue wait; it
        // cannot guarantee the driver call itself has zero wall latency.
        // Fixed-refresh interval 1, no tearing. No retry on busy/occluded.
        hr=chain->Present(1,DXGI_PRESENT_DO_NOT_WAIT);
        auto status=classify(hr);
        pipeline.finish(token,status==Status::Accepted?Result::Accepted:
            status==Status::Error?Result::Failed:Result::Abandoned);
        if(status!=Status::Accepted)pipeline.cancelPair();
        return {status,0,token,hr};
    }
private:
    GeneratedVideoDraw m_draw;
    GeneratedContextState m_state;
};
