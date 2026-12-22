#pragma once
#include "streamcheckmetrics.h"
#include "streamcheckreport.h"
#include <QDateTime>

namespace vibelight {

inline QJsonObject automaticMode(const QJsonObject& context)
{
    QJsonObject mode;
    for (auto key : {"width", "height", "fps", "client_configured_bitrate_kbps"})
        mode[key] = context.value(key).toInt();
    const auto codec = context.value("codec").toString();
    mode["codec"] = codec == "HEVC" || codec == "AV1" || codec == "H.264" ? codec : QStringLiteral("unknown");
    mode["ten_bit"] = context.value("ten_bit").toBool();
    return mode;
}

// Revalidate saved settings before displaying or exporting them. Never merge raw JSON.
inline QJsonObject safeAutomaticReport(const QJsonObject& input)
{
    if (input.value("kind") != "automatic_streaming_check" || input.value("schema").toInt() != 1) return {};
    QJsonObject measured;
    const auto values = input.value("measured").toObject();
    for (auto key : {"incoming_frame_rate_including_missing_frames", "mean_decode_ms",
                     "network_dropped_frame_percent", "pacer_dropped_frame_percent",
                     "latest_rtt_ms", "latest_rtt_variance_ms", "recent_received_video_mbps"}) {
        const auto v = values.value(key);
        if (v.isDouble() && v.toDouble() >= 0 && v.toDouble() < 1e12) measured[key] = v;
    }
    auto host = sanitizeCheckHost(input.value("host").toObject());
    const auto session = input.value("host").toObject().value("session").toObject();
    if (host.value("status") == "available" && session.value("status") == "observed") {
        QJsonObject observed{{"status","observed"}, {"scope","paired session snapshot, separate from client sample"}};
        for (auto key : {"host_processing_ms", "encode_call_mean_ms", "encode_call_samples",
                         "elapsed_ms", "applied_bitrate_kbps", "send_failed_frames", "sent_frames"}) {
            const auto value = session.value(key);
            if (value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= 1e12) observed[key] = value;
        }
        host["session"] = observed;
    }
    const auto version = input.value("client_version").toString();
    QJsonObject out{{"kind", "automatic_streaming_check"}, {"schema", 1},
            {"client_version", QRegularExpression("^[A-Za-z0-9.+_-]{1,96}$").match(version).hasMatch() ? version : QString()},
            {"created_utc", QDateTime::fromString(input.value("created_utc").toString(), Qt::ISODate).toUTC().toString(Qt::ISODate)},
            {"stream_at_start", automaticMode(input.value("stream_at_start").toObject())},
            {"elapsed_ms", input.value("elapsed_ms").toInt()},
            {"collection_status", input.value("collection_status") == "passed" ? "passed" : "inconclusive"},
            {"measured", measured}, {"host", host},
            {"limitations", "Sample validity only. Host capture is shared. Frame drops are not packet loss. RTT is not input latency."}};
    const auto commit = input.value("client_commit").toString();
    if (QRegularExpression("^[0-9a-fA-F]{7,40}$").match(commit).hasMatch()) out["client_commit"] = commit;
    return out;
}

// One instance per Session. Times are monotonic milliseconds, counters cumulative.
class AutomaticCheck {
public:
    void enable(bool requested, bool secondary) {
        m_enabled = requested && !secondary;
        if (!m_enabled) m_tracking = m_sampling = false;
    }
    bool enabled() const { return m_enabled; }
    bool finished() const { return m_done; }
    QJsonObject interrupt() {
        if (!m_enabled || m_done) return {};
        return finish({}, 0);
    }
    QJsonObject observe(quint32 now, const QJsonObject& context, CheckCounters counters, bool manual) {
        if (!m_enabled || m_done) return {};
        if (manual) {
            m_tracking = m_sampling = false;
            return {};
        }
        const auto mode = automaticMode(context);
        const bool lost = !counters.decoded || counters.decoded < m_previous.decoded ||
                          counters.frames < m_previous.frames || now - m_last > 3500 || mode != m_mode;
        if (m_sampling && lost) return interrupt();
        if (!m_tracking || lost || (!m_sampling && now - m_progress > 3000)) {
            m_tracking = counters.decoded > 0 && mode.value("width").toInt() > 0 && mode.value("fps").toInt() > 0;
            m_mode = mode;
            m_since = m_progress = now;
        }
        if (counters.decoded > m_previous.decoded) m_progress = now;
        m_previous = counters;
        m_last = now;
        if (!m_tracking) return {};
        const quint32 elapsed = now - m_since;
        if (!m_sampling && elapsed >= 15000) {
            m_sampling = true;
            m_since = now;
            m_first = counters;
        } else if (m_sampling && elapsed >= 10000) {
            return finish(checkMetrics(m_first, counters, elapsed), elapsed);
        }
        return {};
    }

    static QJsonObject windowReport(const CheckMetrics& m, quint32 elapsed, const QJsonObject& mode) {
        QJsonObject values;
        if (m.countersValid) {
            values["incoming_frame_rate_including_missing_frames"] = m.observedFps;
            values["network_dropped_frame_percent"] = m.networkDropPercent;
            if (m.decodeAvailable) {
                values["mean_decode_ms"] = m.decodeMs;
                values["pacer_dropped_frame_percent"] = m.pacerDropPercent;
            }
        }
        return {{"kind","automatic_streaming_check"}, {"schema",1}, {"stream_at_start",mode},
                {"created_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                {"elapsed_ms",double(elapsed)}, {"measured",values},
                {"collection_status",m.sufficientVideo && m.decodeAvailable ? "passed" : "inconclusive"}};
    }
private:
    QJsonObject finish(const CheckMetrics& m, quint32 elapsed) {
        m_done = true;
        return windowReport(m, elapsed, m_mode);
    }
    bool m_enabled = false, m_tracking = false, m_sampling = false, m_done = false;
    quint32 m_since = 0, m_last = 0, m_progress = 0;
    CheckCounters m_previous{}, m_first{};
    QJsonObject m_mode;
};
}
