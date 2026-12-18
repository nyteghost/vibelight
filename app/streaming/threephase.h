#pragma once

#include "automaticcheck.h"

namespace vibelight {

// SDL ticks wrap. Bound every transition relative to the same start time
// so a late host reply can never move the next measurement window.
class ThreePhase {
public:
    enum class Step { Wait, Begin, End, Advance, Finish, Expired };
    bool active() const { return m_armed || m_running; }
    bool running() const { return m_running; }
    int index() const { return m_index; }
    void cancel() { *this = ThreePhase{}; }
    void arm(quint32 now) { cancel(); m_armed = true; m_start = now; }
    bool start(quint32 now) {
        if (!m_armed) return false;
        if (now - m_start >= 60000) { cancel(); return false; }
        m_start = now;
        m_armed = false;
        m_running = true;
        return true;
    }
    Step tick(quint32 now) {
        if (!active()) return Step::Wait;
        const auto elapsed = now - m_start;
        if (m_armed) {
            if (elapsed < 60000) return Step::Wait;
            cancel();
            return Step::Expired;
        }
        const quint32 due = 20000u * m_index + (m_stage == 0 ? 5000 : m_stage == 1 ? 15000 : 20000);
        if (elapsed < due) return Step::Wait;
        if (elapsed - due > 1000) { cancel(); return Step::Expired; }
        if (m_stage == 0) { ++m_stage; return Step::Begin; }
        if (m_stage == 1) { ++m_stage; return Step::End; }
        if (m_index == 2) { cancel(); return Step::Finish; }
        ++m_index;
        m_stage = 0;
        return Step::Advance;
    }
private:
    quint32 m_start = 0;
    int m_index = 0, m_stage = 0;
    bool m_armed = false, m_running = false;
};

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
