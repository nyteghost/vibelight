#pragma once

#include "automaticcheck.h"

namespace vibelight {

// SDL ticks wrap. Bound every transition relative to the same start time
// so a late host reply can never move the next measurement window.
class ThreePhase {
public:
    enum class Step { Wait, Begin, End, Advance, Finish, Expired, Interrupted };
    bool active() const { return m_armed || m_running; }
    bool running() const { return m_running; }
    int index() const { return m_index; }
    const char* status() const { return m_status; }
    void cancel() {
        if (active()) stop("Canceled");
    }
    // SDL may briefly report no keyboard focus between two of our windows.
    // Nothing is recorded while armed, so only a running sample can lose focus.
    bool observeFocus(quint32 now, bool owned) {
        if (!m_running || owned) {
            m_focusPending = false;
            return false;
        }
        if (!m_focusPending) {
            m_focusPending = true;
            m_focusLostAt = now;
        }
        if (now - m_focusLostAt < 250u) return false;
        interrupt("Stopped: lost focus, partial ZIP");
        return true;
    }
    void exportFinished(bool saved) {
        if (!m_saving) return;
        if (saved && m_partial) m_saving = false; // keep showing why it stopped
        else stop(saved ? "ZIP saved" : "ZIP save failed");
    }
    bool savingPartial() const { return m_saving && m_partial; }
    void arm(quint32 now) { stop("Armed: press Space"); m_armed = true; m_start = now; }
    bool start(quint32 now) {
        if (!m_armed) return false;
        if (now - m_start >= 60000) { stop("Arm expired"); return false; }
        m_start = now;
        m_armed = false;
        m_running = true;
        m_status = "Recording";
        return true;
    }
    Step tick(quint32 now) {
        if (!active()) return Step::Wait;
        const auto elapsed = now - m_start;
        if (m_armed) {
            if (elapsed < 60000) return Step::Wait;
            stop("Arm expired");
            return Step::Expired;
        }
        const quint32 due = 20000u * m_index + (m_stage == 0 ? 5000 : m_stage == 1 ? 15000 : 20000);
        if (elapsed < due) return Step::Wait;
        if (elapsed - due > 1000) { interrupt("Stopped: stream stalled, partial ZIP"); return Step::Interrupted; }
        if (m_stage == 0) { ++m_stage; return Step::Begin; }
        if (m_stage == 1) { ++m_stage; return Step::End; }
        if (m_index == 2) { stop("Saving ZIP"); m_saving = true; return Step::Finish; }
        ++m_index;
        m_stage = 0;
        return Step::Advance;
    }
private:
    void stop(const char* status) {
        *this = ThreePhase{};
        m_status = status;
    }
    // Measured windows are still exported, so a stopped run explains itself.
    void interrupt(const char* status) {
        stop(status);
        m_saving = m_partial = true;
    }
    const char* m_status = "requires local player / saves ZIP";
    bool m_saving = false, m_partial = false;
    bool m_focusPending = false;
    quint32 m_focusLostAt = 0;
    quint32 m_start = 0;
    int m_index = 0, m_stage = 0;
    bool m_armed = false, m_running = false;
};

inline QJsonObject threePhaseReport(const QString& startedUtc, const QJsonArray& phases, const char* stoppedReason)
{
    QJsonObject report{{"kind","three_phase_check"}, {"schema",1}, {"started_utc",startedUtc}, {"phases",phases},
        {"limitations","Match timestamps and source cadence with the local player record. Phase names describe intended workloads only. Idle may supply few frames. No physical latency estimate."}};
    if (stoppedReason) {
        // Leave out "host" so the exporter still asks for the host version.
        report["collection_status"] = "inconclusive";
        report["stopped_reason"] = stoppedReason;
    } else {
        report["collection_status"] = "requires_player_record";
        report["host"] = QJsonObject{{"status","see_individual_windows"}};
    }
    return report;
}

inline QJsonObject phaseSample(const QJsonObject& start, const QJsonObject& end,
                               CheckCounters first, CheckCounters last, quint32 elapsed)
{
    auto mode = automaticMode(start);
    const bool stable = mode == automaticMode(end) && mode.value("width").toInt() == 1920 &&
                        mode.value("height").toInt() == 1080 && mode.value("fps").toInt() == 60;
    auto report = AutomaticCheck::windowReport(stable ? checkMetrics(first, last, elapsed) : CheckMetrics{},
                                                elapsed, mode);
    report["host"] = QJsonObject{{"status", "unavailable"}};
    return report;
}
}
