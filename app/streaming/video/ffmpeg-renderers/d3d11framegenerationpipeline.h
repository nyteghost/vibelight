#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include "d3d11framedecodersnapshot.h"
#include "d3d11framegenerationprocessor.h"
#include "d3d11framegputiming.h"
#include "streaming/video/generatedslotcontroller.h"

// Standalone single-render-thread integration boundary. No live Pacer,
// swapchain or decoder ownership. All calls use one immediate context;
// caller ensures completed decoder writes, unbound output SRVs, and ordered
// GPU consumption before reuse. No CPU readback, sleep, or explicit flush.
class FrameGenerationPipeline {
public:
    using Source=vibelight::framegen::Source;
    using Controller=vibelight::framegen::GeneratedSlotController;
    using Kind=vibelight::framegen::WorkKind;
    using Input=FrameGenerationProcessor::Input;
    using Output=FrameGenerationProcessor::Output;
    struct Config {
        unsigned width=0,height=0;
        int fps=0,displayHz=0,factor=0;
        bool hdr=false,vrr=false;
        uint64_t epoch=0,realReserveUs=0;
    };
    struct SourceFrame {
        Source source{};
        Input views{};
        // Caller-defined stable identity for range, matrix, primaries,
        // transfer and chroma siting. Zero = unknown/unsupported.
        uint64_t colorIdentity=0;
    };
    struct Prepared {Controller::Ticket ticket{};Output views{};uint64_t wakeUs=0;};
    HRESULT initialize(ID3D11Device* device,ID3D11DeviceContext* ctx,
                       decltype(&D3DCompile) compile,bool pruned=false){
        if(m_context||m_attempted||!device||!ctx||!compile)return E_INVALIDARG;
        m_attempted=true;
        HRESULT hr=m_timing.initialize(device,ctx);if(FAILED(hr))return hr;
        for(auto& snapshot:m_snapshots){
            hr=snapshot.initialize(device,compile);if(FAILED(hr))return hr;
        }
        hr=m_processor.initialize(device,compile,pruned);if(FAILED(hr))return hr;
        m_context=ctx;return S_OK;
    }
    bool configure(Config c){
        cancelPair();m_configured=false;
        if(!m_context||m_timing.failed()||m_generation==UINT64_MAX||
           c.width>1280||c.height>720||c.width%2||c.height%2||
           !vibelight::framegen::eligible(c.factor,c.fps,c.displayHz,int(c.width),int(c.height),c.hdr,c.vrr)||
           !c.epoch||!c.realReserveUs||c.realReserveUs>=1000000u/unsigned(c.fps))return false;
        m_config=c;m_period=1000000u/unsigned(c.fps);
        m_budget.reset(++m_generation);m_slots.resetEpoch();
        m_seen=false;m_configured=true;return true;
    }
    void poll(uint64_t nowUs){
        m_timing.poll([&](const vibelight::framegen::WorkSample& s){m_budget.observe(s,nowUs);});
        if(m_timing.failed()){cancelPair();m_configured=false;}
    }
    // Explicit OFFLINE calibration only: owner guarantees no active playback,
    // real frame deadline or other latency-sensitive work. Never returns a
    // presentation ticket. Use representative moving content, not just a
    // static synthetic fixture, before considering live admission.
    bool calibrateOffline(SourceFrame a,SourceFrame b,uint64_t nowUs){
        if(!m_configured||m_pair||!matching(a,b)||!nowUs||m_timing.failed())return false;
        if(!capturePair(a,b,nowUs))return false;
        bool timed=m_timing.begin(Kind::Phase,m_generation,nowUs);
        auto out=m_processor.render(m_context.Get(),0.5f);
        if(timed)m_timing.end();
        m_processor.invalidate();
        for(auto& snapshot:m_snapshots)snapshot.invalidate();
        return out.luma&&out.chroma;
    }
    // Called only with an independently budgeted real-frame lookahead.
    // Reject stale/missing cost evidence BEFORE submitting GPU work.
    bool beginPair(SourceFrame a,SourceFrame b,uint64_t nowUs,
                   uint64_t realDeadlineUs,uint64_t guardUs,bool realDue,bool sceneCut){
        if(!m_configured||!matching(a,b)||!nowUs||m_timing.failed())return false;
        if(m_seen&&b.source.id<=m_lastId)return false;
        cancelPair();m_seen=true;m_lastId=b.source.id;
        if(realDue||sceneCut||!guardUs||guardUs>50000||
           !m_budget.allows(nowUs,m_period,m_config.factor,m_config.realReserveUs))return false;
        const auto e=m_budget.estimate(nowUs);
        const auto p=vibelight::framegen::plan(a.source,b.source,m_config.factor,m_period,
                                              nowUs,e.pairUs+e.phaseUs,false);
        bool feasible=false;
        for(unsigned i=0;i<p.count;i++){
            if(realDeadlineUs>p.targetUs[i]&&realDeadlineUs-p.targetUs[i]>=guardUs)feasible=true;
        }
        if(!feasible)return false;
        if(!m_slots.startPair(a.source,b.source,m_config.factor,m_period,false))return false;
        if(!capturePair(a,b,nowUs)){cancelPair();return false;}
        m_pair=true;return true;
    }
    Prepared prepare(uint64_t nowUs,uint64_t slackUs,uint64_t realDeadlineUs,
                     uint64_t guardUs,bool realDue){
        if(!m_pair)return {};
        if(realDue||m_timing.failed()||!m_budget.allows(nowUs,m_period,m_config.factor,m_config.realReserveUs)){
            cancelPair();return {};
        }
        auto e=m_budget.estimate(nowUs);
        auto d=m_slots.take(nowUs,e.phaseUs,slackUs,realDeadlineUs,guardUs,false);
        if(!d.ticket.token)return {{},{},d.wakeUs};
        bool timed=m_timing.begin(Kind::Phase,m_generation,nowUs);
        auto output=m_processor.render(m_context.Get(),d.ticket.phase);
        if(timed)m_timing.end();
        if(!output.luma||!output.chroma){
            m_slots.finish(d.ticket.token,Controller::Result::Failed);cancelPair();return {};
        }
        m_prepared=d.ticket.token;m_authorized=false;
        return {d.ticket,output,0};
    }
    bool authorize(uint64_t token,uint64_t nowUs,uint64_t realDeadlineUs,
                   uint64_t guardUs,bool realDue){
        if(!token||token!=m_prepared||m_authorized)return false;
        if(m_timing.failed()||!m_budget.allows(nowUs,m_period,m_config.factor,m_config.realReserveUs)){
            cancelPair();return false;
        }
        if(!m_slots.authorize(token,nowUs,realDeadlineUs,guardUs,realDue)){
            m_prepared=0;if(realDue)cancelPair();return false;
        }
        m_authorized=true;return true;
    }
    bool finish(uint64_t token,Controller::Result result){
        if(!token||token!=m_prepared||
           (result==Controller::Result::Accepted&&!m_authorized))return false;
        if(!m_slots.finish(token,result))return false;
        m_prepared=0;m_authorized=false;return true;
    }
    void cancelPair(){
        m_slots.cancel();m_processor.invalidate();
        for(auto& snapshot:m_snapshots)snapshot.invalidate();
        m_pair=false;m_prepared=0;m_authorized=false;
    }
    auto estimate(uint64_t nowUs)const{return m_budget.estimate(nowUs);}
    bool allows(uint64_t nowUs)const{return m_configured&&!m_timing.failed()&&
        m_budget.allows(nowUs,m_period,m_config.factor,m_config.realReserveUs);}
    const Controller::Counters& counters()const{return m_slots.counters();}
private:
    bool matching(const SourceFrame& a,const SourceFrame& b)const{
        return a.source.epoch==m_config.epoch&&b.source.epoch==m_config.epoch&&
            a.colorIdentity&&a.colorIdentity==b.colorIdentity&&
            a.views.luma&&a.views.chroma&&b.views.luma&&b.views.chroma&&
            vibelight::framegen::plan(a.source,b.source,m_config.factor,m_period,0,0,false).count;
    }
    bool capturePair(const SourceFrame& a,const SourceFrame& b,uint64_t nowUs){
        // Pair timing includes both GPU snapshots plus motion/scene passes.
        bool timed=m_timing.begin(Kind::Pair,m_generation,nowUs);
        auto x=m_snapshots[0].capture(m_context.Get(),a.views.luma,a.views.chroma,m_config.width,m_config.height);
        auto y=m_snapshots[1].capture(m_context.Get(),b.views.luma,b.views.chroma,m_config.width,m_config.height);
        bool ok=x.luma&&x.chroma&&y.luma&&y.chroma&&
            m_processor.beginPair(m_context.Get(),{x.luma,x.chroma},{y.luma,y.chroma},m_config.width,m_config.height);
        if(timed)m_timing.end();
        if(!ok){m_processor.invalidate();for(auto& snapshot:m_snapshots)snapshot.invalidate();}
        return ok;
    }
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    FrameDecoderSnapshot m_snapshots[2];
    FrameGenerationProcessor m_processor;
    FrameGpuTiming m_timing;
    vibelight::framegen::WorkBudget m_budget;
    Controller m_slots;
    Config m_config{};
    uint64_t m_generation=0,m_period=0,m_lastId=0,m_prepared=0;
    bool m_attempted=false,m_configured=false,m_pair=false,m_seen=false,m_authorized=false;
};
