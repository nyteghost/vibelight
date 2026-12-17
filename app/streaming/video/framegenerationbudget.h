#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <array>
#include <algorithm>
#include <cstdint>
namespace vibelight { namespace framegen {
enum class WorkKind { Pair, Phase };
struct WorkSample {
    WorkKind kind=WorkKind::Pair;
    uint64_t generation=0, submittedUs=0, durationUs=0;
};
// One owner's monotonic clock. Reset on device, dimensions, workload or
// presentation epoch change. Historical timings are estimates, not guarantees.
class WorkBudget {
    struct History {
        std::array<WorkSample,8> values{};
        unsigned count=0,next=0;
        uint64_t newest=0;
    };
public:
    void reset(uint64_t generation){m_generation=generation;m_pair={};m_phase={};}
    bool observe(const WorkSample& s,uint64_t nowUs){
        if(!m_generation||s.generation!=m_generation||!s.durationUs||
           !s.submittedUs||s.submittedUs>nowUs||nowUs-s.submittedUs>500000)return false;
        auto& h=s.kind==WorkKind::Pair?m_pair:m_phase;
        if(s.submittedUs<=h.newest)return false;
        h.newest=s.submittedUs;
        h.values[h.next]=s;h.next=(h.next+1)%h.values.size();
        h.count=std::min<unsigned>(h.count+1,h.values.size());
        return true;
    }
    struct Estimate {uint64_t pairUs=0,phaseUs=0;bool valid=false;};
    Estimate estimate(uint64_t nowUs)const{
        auto p=recentMax(m_pair,nowUs),s=recentMax(m_phase,nowUs);
        if(!p||!s||p>50000||s>50000)return {};
        // 25% margin plus 250 us per operation. No measured overlap assumed.
        return {p+p/4+250,s+s/4+250,true};
    }
    bool allows(uint64_t nowUs,uint64_t sourcePeriodUs,int factor,
                uint64_t reservedForRealUs)const{
        if(factor<2||factor>4||sourcePeriodUs<10000||sourcePeriodUs>50000||
           !reservedForRealUs||reservedForRealUs>=sourcePeriodUs)return false;
        auto e=estimate(nowUs);
        if(!e.valid)return false;
        return e.pairUs+e.phaseUs*unsigned(factor-1)<=sourcePeriodUs-reservedForRealUs &&
               e.phaseUs<sourcePeriodUs/unsigned(factor);
    }
private:
    static uint64_t recentMax(const History& h,uint64_t now){
        unsigned n=0;uint64_t peak=0;
        for(unsigned i=0;i<h.count;i++){
            const auto& s=h.values[i];
            if(s.submittedUs<=now&&now-s.submittedUs<=500000){
                ++n;peak=std::max(peak,s.durationUs);
            }
        }
        return n>=4?peak:0;
    }
    uint64_t m_generation=0;
    History m_pair{},m_phase{};
};
}}
