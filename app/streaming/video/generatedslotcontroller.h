#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include "framegenerationpolicy.h"

namespace vibelight {
namespace framegen {
// Standalone, single-owner controller. All times are on one monotonic clock.
// A caller owns actual GPU work, waits, native presentation and real frames.
// This class never delays real frames, allocates GPU resources or sleeps.
class GeneratedSlotController {
public:
    struct Counters {
        uint64_t planned=0, issued=0, accepted=0, failed=0;
        uint64_t late=0, realPriority=0, unsafeBudget=0, cancelled=0;
    };
    struct Ticket {
        uint64_t token=0, targetUs=0, epoch=0, priorId=0, nextId=0;
        float phase=0;
    };
    struct Decision {
        Ticket ticket{};
        uint64_t wakeUs=0; // zero means no scheduled synthetic wake
    };
    enum class Result { Accepted, Failed, Abandoned };

    // A real source pair must have independently established playout lookahead.
    // Duplicate or out-of-order pairs in the same epoch cannot create new slots.
    bool startPair(Source a,Source b,int factor,uint64_t periodUs,bool sceneCut) {
        if(m_seen && b.epoch==m_epoch && b.id<=m_lastId)return false;
        cancel();
        if(a.epoch!=b.epoch)return false;
        m_seen=true;m_epoch=b.epoch;m_lastId=b.id;
        m_plan=plan(a,b,factor,periodUs,0,0,sceneCut);
        m_a=a;m_b=b;m_next=0;
        m_counts.planned+=m_plan.count;
        return m_plan.count!=0;
    }

    // Required preparation cost and real-frame deadline must be measured or
    // supplied by the owner. Unknown values fail closed. slack is the
    // permissible early wake window; guard protects the next real slot.
    Decision take(uint64_t nowUs,uint64_t requiredUs,uint64_t slackUs,
                  uint64_t realDeadlineUs,uint64_t guardUs,bool realDue) {
        if(realDue){skipForReal();return {};}
        if(m_active.token)return {}; // no concurrent generated work
        if(!requiredUs||!realDeadlineUs||!guardUs||
           requiredUs>50000||slackUs>50000||guardUs>50000){
            m_counts.unsafeBudget+=m_plan.count-m_next;m_next=m_plan.count;return {};
        }
        while(m_next<m_plan.count){
            const auto target=m_plan.targetUs[m_next];
            if(realDeadlineUs<=target||realDeadlineUs-target<guardUs){
                ++m_next;++m_counts.realPriority;continue;
            }
            if(target<=nowUs||target-nowUs<requiredUs){
                ++m_next;++m_counts.late;continue;
            }
            const uint64_t wake=target>requiredUs+slackUs?target-requiredUs-slackUs:0;
            if(nowUs<wake)return {{},wake};
            if(m_token==std::numeric_limits<uint64_t>::max()){
                m_counts.unsafeBudget+=m_plan.count-m_next;m_next=m_plan.count;return {};
            }
            m_active={++m_token,target,m_a.epoch,m_a.id,m_b.id,m_plan.phase[m_next++]};
            ++m_counts.issued;
            return {m_active,0};
        }
        return {};
    }

    // Recheck immediately before a synthetic native submission. Real work
    // that becomes due while compute was running wins. A denied ticket is
    // retired; the owner must not submit it later.
    bool authorize(uint64_t token,uint64_t nowUs,uint64_t realDeadlineUs,
                   uint64_t guardUs,bool realDue) {
        if(!token||token!=m_active.token)return false;
        if(realDue){skipForReal();return false;}
        if(!realDeadlineUs||!guardUs||guardUs>50000){
            ++m_counts.unsafeBudget;m_active={};return false;
        }
        if(realDeadlineUs<=m_active.targetUs||realDeadlineUs-m_active.targetUs<guardUs){
            ++m_counts.realPriority;m_active={};return false;
        }
        if(nowUs>m_active.targetUs){
            ++m_counts.late;m_active={};return false;
        }
        return true;
    }

    // Accepted means the native API accepted a generated presentation call.
    // It is NOT a confirmed display, decoded frame, or network frame.
    bool finish(uint64_t token,Result result) {
        if(!token||token!=m_active.token)return false;
        if(result==Result::Accepted)++m_counts.accepted;
        else if(result==Result::Failed)++m_counts.failed;
        else ++m_counts.cancelled;
        m_active={};return true;
    }
    void cancel() {
        m_counts.cancelled+=m_plan.count-m_next+(m_active.token?1:0);
        m_plan={};m_next=0;m_active={};
    }
    void resetEpoch() {cancel();m_seen=false;}
    const Counters& counters() const {return m_counts;}
private:
    void skipForReal(){
        m_counts.realPriority+=m_plan.count-m_next+(m_active.token?1:0);
        m_next=m_plan.count;m_active={};
    }
    Plan m_plan{};
    Source m_a{},m_b{};
    unsigned m_next=0;
    uint64_t m_token=0,m_epoch=0,m_lastId=0;
    bool m_seen=false;
    Ticket m_active{};
    Counters m_counts{};
};
}
}
