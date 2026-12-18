#pragma once

// Small pieces of Vibelight logic with no Qt or SDL dependencies, so they can be unit tested
// on their own (see tests/logic_tests.cpp, run by CI).

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace vibelight {

class IdleSessionGuard
{
public:
    // SDL_GetTicks() is uint32; subtraction stays correct across wraparound.
    static constexpr std::uint32_t idleTimeoutMs = 30u * 60u * 1000u;
    static constexpr std::uint32_t responseTimeoutMs = 2u * 60u * 1000u;

    explicit IdleSessionGuard(std::uint32_t now) : m_LastInput(now) {}
    void noteInput(std::uint32_t now) {
        if (!m_PromptOpen) m_LastInput = now;
    }
    bool needsPrompt(std::uint32_t now) const {
        return !m_PromptOpen && (now - m_LastInput) >= idleTimeoutMs;
    }
    void promptOpened(std::uint32_t now) {
        m_PromptOpen = true;
        m_PromptStart = now;
    }
    bool promptExpired(std::uint32_t now) const {
        return m_PromptOpen && (now - m_PromptStart) >= responseTimeoutMs;
    }
    unsigned int responseSecondsLeft(std::uint32_t now) const {
        if (!m_PromptOpen) return 0;
        const std::uint32_t elapsed = now - m_PromptStart;
        if (elapsed >= responseTimeoutMs) return 0;
        return (responseTimeoutMs - elapsed + 999u) / 1000u;
    }
    void confirmed(std::uint32_t now) {
        m_LastInput = now;
        m_PromptOpen = false;
    }
private:
    std::uint32_t m_LastInput;
    std::uint32_t m_PromptStart = 0;
    bool m_PromptOpen = false;
};


// Maps one ASCII character to the Windows virtual-key code that types it on a US keyboard.
// Returns false for characters that have no key (accents, emoji, other control characters).
inline bool asciiToKey(char c, unsigned short& vk, bool& shift)
{
    shift = false;

    if (c >= 'a' && c <= 'z') { vk = (unsigned short)(0x41 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'Z') { vk = (unsigned short)(0x41 + (c - 'A')); shift = true; return true; }
    if (c >= '0' && c <= '9') { vk = (unsigned short)(0x30 + (c - '0')); return true; }

    static const char kShiftedDigits[] = ")!@#$%^&*(";
    for (int i = 0; i < 10; i++) {
        if (c == kShiftedDigits[i]) { vk = (unsigned short)(0x30 + i); shift = true; return true; }
    }

    static const struct { char plain; char shifted; unsigned short vk; } kPunct[] = {
        {'-', '_', 0xBD}, {'=', '+', 0xBB}, {'[', '{', 0xDB}, {']', '}', 0xDD},
        {'\\', '|', 0xDC}, {';', ':', 0xBA}, {'\'', '"', 0xDE}, {',', '<', 0xBC},
        {'.', '>', 0xBE}, {'/', '?', 0xBF}, {'`', '~', 0xC0},
    };
    for (const auto& p : kPunct) {
        if (c == p.plain) { vk = p.vk; return true; }
        if (c == p.shifted) { vk = p.vk; shift = true; return true; }
    }

    if (c == ' ') { vk = 0x20; return true; }
    if (c == '\n' || c == '\r') { vk = 0x0D; return true; }
    if (c == '\t') { vk = 0x09; return true; }

    return false;
}

// Runs something at most once per interval on the SDL event loop, which can spin once per
// input event (thousands per second with a high-rate mouse). Safe across SDL_GetTicks() wrap.
class IntervalGate
{
public:
    explicit IntervalGate(std::uint32_t intervalMs) : m_Interval(intervalMs) {}

    bool due(std::uint32_t now)
    {
        if (m_Started && now - m_Last < m_Interval) {
            return false;
        }
        m_Started = true;
        m_Last = now;
        return true;
    }

private:
    std::uint32_t m_Interval;
    std::uint32_t m_Last = 0;
    bool m_Started = false;
};

// Decides when to read the local clipboard. Reading it copies the whole text and, on X11,
// waits on the clipboard owner, so it should happen only when SDL reports a change
// (SDL_CLIPBOARDUPDATE). Until the first such event proves the platform sends them, fall
// back to a slow poll so external copies are still noticed.
class ClipboardChangeGate
{
public:
    explicit ClipboardChangeGate(std::uint32_t fallbackPollMs) : m_FallbackPollMs(fallbackPollMs) {}

    void noteChanged()
    {
        m_EventsSeen = true;
        m_Dirty = true;
    }

    bool shouldRead(std::uint32_t now) const
    {
        if (m_Dirty) return true;
        return !m_EventsSeen && now - m_LastRead >= m_FallbackPollMs;
    }

    void markRead(std::uint32_t now)
    {
        m_Dirty = false;
        m_LastRead = now;
    }

private:
    std::uint32_t m_FallbackPollMs;
    std::uint32_t m_LastRead = 0;
    bool m_Dirty = true;        // read once at the start of the stream
    bool m_EventsSeen = false;
};

// How often automatic clipboard sync asks the host for its clipboard. Each request is a new
// HTTPS connection and, on a Linux host, a helper process, so back off while nothing changes.
class ClipboardPullBackoff
{
public:
    ClipboardPullBackoff(std::uint32_t minMs, std::uint32_t maxMs) : m_Min(minMs), m_Max(maxMs), m_Current(minMs) {}

    std::uint32_t intervalMs() const { return m_Current; }
    void noteUnchanged() { m_Current = (std::min)(m_Max, m_Current * 2); }
    void noteActivity() { m_Current = m_Min; }

private:
    std::uint32_t m_Min;
    std::uint32_t m_Max;
    std::uint32_t m_Current;
};

// One step of typing text as key presses: a US-layout key (with Shift if needed), or a
// character with no key, sent as UTF-8 text.
struct TypingStep {
    enum Kind { Key, Text } kind;
    unsigned short vk;
    bool shift;
    std::string text;
};

// Plans how to type UTF-8 text as key presses. A CRLF is one Enter; non-ASCII characters
// (1-4 bytes) are never split.
inline std::vector<TypingStep> planKeyTyping(const char* utf8, size_t length)
{
    std::vector<TypingStep> steps;
    for (size_t i = 0; i < length; ) {
        const unsigned char c = (unsigned char)utf8[i];
        if (c == '\r' && i + 1 < length && utf8[i + 1] == '\n') {
            i++;
            continue;
        }
        unsigned short vk = 0;
        bool shift = false;
        if (c < 0x80 && asciiToKey((char)c, vk, shift)) {
            steps.push_back(TypingStep{TypingStep::Key, vk, shift, {}});
            i++;
            continue;
        }
        size_t len = 1;
        while (i + len < length && ((unsigned char)utf8[i + len] & 0xC0) == 0x80 && len < 4) {
            len++;
        }
        steps.push_back(TypingStep{TypingStep::Text, 0, false, std::string(utf8 + i, len)});
        i += len;
    }
    return steps;
}

// The bitrate (in whole Mbps) to suggest after a connection check.
//   dropPercent  - share of frames the network dropped during the check
//   rttMs        - round-trip time, 0 if unknown
//   receivedMbps - video bitrate the stream actually received during the check
inline double suggestBitrateMbps(double currentMbps, double dropPercent, unsigned int rttMs, double receivedMbps)
{
    double suggested = currentMbps;

    if (dropPercent >= 3.0) {
        suggested = currentMbps * 0.6;
    }
    else if (dropPercent >= 1.0) {
        suggested = currentMbps * 0.8;
    }
    else if (dropPercent < 0.3 && (rttMs == 0 || rttMs < 30) && receivedMbps >= currentMbps * 0.8) {
        // Clean, and the stream is actually using what it was given: there may be room to grow
        suggested = (std::min)(currentMbps * 1.25, 150.0);
    }

    return (std::max)(5.0, (double)(int)(suggested + 0.5));
}

// What a connection check found to be the limiting factor
enum class Bottleneck { None, Network, Jitter, Decoder };

// Everything the connection check measured over its window
struct ConnectionSample {
    double currentMbps = 0;        // configured bitrate
    double receivedMbps = 0;       // bitrate actually received
    double dropPercent = 0;        // frames lost on the network
    unsigned int rttMs = 0;        // 0 if unknown
    unsigned int rttVarianceMs = 0;
    double avgDecodeMs = 0;        // 0 if unknown
    double pacerDropPercent = 0;   // frames decoded but dropped before display
    double fps = 60;               // stream frame rate
};

struct BitrateAdvice {
    double mbps = 0;               // bitrate to suggest (whole Mbps)
    Bottleneck bottleneck = Bottleneck::None;
};

// Like suggestBitrateMbps, but also tells a slow network from a slow PC. Lowering the bitrate
// helps with the first and does little for the second, so a decoder-limited stream is left at
// its bitrate and the caller suggests a lighter resolution, frame rate or codec instead.
inline BitrateAdvice analyzeConnection(const ConnectionSample& s)
{
    BitrateAdvice advice;
    advice.mbps = suggestBitrateMbps(s.currentMbps, s.dropPercent, s.rttMs, s.receivedMbps);

    const double frameMs = 1000.0 / (s.fps > 1.0 ? s.fps : 60.0);
    const bool networkLossy = s.dropPercent >= 1.0;
    // Decoding takes most of the frame time, or frames reach the PC but are dropped before display
    const bool decoderBound = (s.avgDecodeMs > frameMs * 0.8) ||
                              (s.pacerDropPercent >= 2.0 && !networkLossy);
    // A jumpy connection: round-trip variance is large next to the round-trip itself
    const bool jittery = s.rttVarianceMs >= 15 && s.rttVarianceMs * 2 >= s.rttMs;

    if (decoderBound && !networkLossy) {
        advice.bottleneck = Bottleneck::Decoder;
        advice.mbps = (std::max)(5.0, (double)(int)(s.currentMbps + 0.5));
    }
    else if (networkLossy) {
        advice.bottleneck = Bottleneck::Network;
    }
    else if (jittery) {
        // No loss yet, but the path is unsteady: don't grow, shave a little for headroom
        advice.bottleneck = Bottleneck::Jitter;
        advice.mbps = (std::max)(5.0, (double)(int)(s.currentMbps * 0.9 + 0.5));
    }

    return advice;
}

// Automatic bitrate control for a running stream. Feed it one sample every few seconds; it says
// when to change the bitrate. Built to be calm: it cuts quickly when frames are being lost, climbs
// slowly after a long clean stretch, never goes above the bitrate the person chose, and backs off
// from raising again if a raise was followed by loss. Pure logic, no clock or network inside.
class AutoBitrateController
{
public:
    explicit AutoBitrateController(double ceilingMbps)
        : m_Ceiling(ceilingMbps), m_Current(ceilingMbps), m_Floor((std::max)(5.0, ceilingMbps * 0.25)) {}

    double currentMbps() const { return m_Current; }

    // update() makes a tentative decision before the network request completes.
    // Reconcile that decision with the bitrate the host actually accepted, or
    // restore the last confirmed bitrate when the request fails. Do not enforce
    // the local floor here: a host can legitimately clamp below it.
    void syncAppliedMbps(double actualMbps)
    {
        if (std::isfinite(actualMbps) && actualMbps > 0.0) {
            m_Current = (std::min)(m_Ceiling, actualMbps);
        }
    }

    // dropPercent: frames lost on the network during this window. decoderBound: the PC, not the
    // network, is the limit (changing the bitrate won't help). Returns the new bitrate in Mbps,
    // or 0 if nothing should change.
    double update(unsigned long long nowMs, double dropPercent, bool decoderBound)
    {
        if (decoderBound) {
            m_CleanSinceMs = nowMs;
            return 0;
        }

        const bool heavy = dropPercent >= 3.0;
        const bool lossy = dropPercent >= 1.5;
        const bool clean = dropPercent < 0.2;

        if (heavy || lossy) {
            // Two lossy windows in a row before a gentle cut; a heavy one cuts at once
            m_LossyStreak++;
            m_CleanSinceMs = nowMs;
            if (heavy || m_LossyStreak >= 2) {
                if (m_Current <= m_Floor + 0.01 || nowMs < m_NextCutMs) {
                    return 0;
                }
                if (m_RaisedAtMs != 0 && nowMs - m_RaisedAtMs < 20000) {
                    // The last raise didn't hold: wait longer before trying again
                    m_RaiseWaitMs = (std::min)(m_RaiseWaitMs * 2, 300000ull);
                }
                m_RaisedAtMs = 0;
                m_LossyStreak = 0;
                m_NextCutMs = nowMs + 8000;
                return apply(m_Current * (heavy ? 0.6 : 0.8));
            }
            return 0;
        }

        m_LossyStreak = 0;
        if (!clean) {
            m_CleanSinceMs = nowMs;     // in between: neither cut nor climb
            return 0;
        }
        if (m_Current >= m_Ceiling - 0.01 || nowMs < m_NextCutMs + 60000 * (m_NextCutMs != 0)) {
            return 0;
        }
        if (nowMs - m_CleanSinceMs < m_RaiseWaitMs) {
            return 0;
        }
        m_RaisedAtMs = nowMs;
        m_CleanSinceMs = nowMs;
        return apply((std::min)(m_Ceiling, m_Current * 1.1 + 1.0));
    }

private:
    double apply(double mbps)
    {
        const double next = (std::max)(m_Floor, (std::min)(m_Ceiling, (double)(int)(mbps + 0.5)));
        if ((int)next == (int)m_Current) {
            return 0;
        }
        m_Current = next;
        return next;
    }

    double m_Ceiling, m_Current, m_Floor;
    unsigned long long m_CleanSinceMs = 0;
    unsigned long long m_NextCutMs = 0;
    unsigned long long m_RaisedAtMs = 0;
    unsigned long long m_RaiseWaitMs = 30000;
    int m_LossyStreak = 0;
};

// Letters that can be the last key of the shortcuts menu hotkey (Ctrl+Alt+Shift+<letter>). The
// others are taken by Vibelight/Moonlight actions: Q Z X S M C D V L E K.
inline const char* menuHotkeyChoices()
{
    return "ABFGHIJNOPRTWY";
}

// Turns a saved setting into a valid hotkey letter, falling back to H.
inline char sanitizeMenuHotkey(const std::string& saved)
{
    if (saved.size() == 1) {
        char c = saved[0];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        for (const char* p = menuHotkeyChoices(); *p != '\0'; p++) {
            if (*p == c) {
                return c;
            }
        }
    }
    return 'H';
}

// Counts bytes moved and reports Mbps, ignoring the first warmupMs (TCP slow start). Same
// semantics as the host's rate_meter_t. Times are milliseconds on any steady clock.
class RateMeter
{
public:
    RateMeter(std::uint64_t startMs, std::uint64_t warmupMs)
        : m_StartMs(startMs), m_MeasureFromMs(startMs + warmupMs) {}

    void add(std::uint64_t bytes, std::uint64_t nowMs) {
        m_TotalBytes += bytes;
        if (nowMs >= m_MeasureFromMs) {
            m_MeasuredBytes += bytes;
        }
    }

    // Nothing if no bytes arrived or the window is empty. If every byte came during the
    // warm-up, falls back to all bytes over the whole window.
    std::optional<double> mbps(std::uint64_t nowMs) const {
        if (m_TotalBytes == 0) {
            return std::nullopt;
        }
        std::uint64_t from = m_MeasureFromMs;
        std::uint64_t bytes = m_MeasuredBytes;
        if (bytes == 0) {
            from = m_StartMs;
            bytes = m_TotalBytes;
        }
        if (nowMs <= from) {
            return std::nullopt;
        }
        return (double)bytes * 8.0 / ((double)(nowMs - from) / 1000.0) / 1e6;
    }

private:
    std::uint64_t m_StartMs, m_MeasureFromMs;
    std::uint64_t m_TotalBytes = 0;
    std::uint64_t m_MeasuredBytes = 0;
};

// Speeds in Mbps; each is empty when that leg wasn't measured.
struct BottleneckInputs
{
    std::optional<double> homeToWork, workToHome, homeUp, homeDown, workUp, workDown;
};

struct BottleneckVerdict
{
    enum Limit { NotMeasured, HomeUpload, WorkDownload, Route, MostlyRoute };
    Limit limit = NotMeasured;
    std::string text;
    int suggestedMbps = 0;   // zero if no safe whole-Mbps estimate
    double capacityMbps = 0; // smallest valid forward TCP measurement
};

// Says what caps the stream bitrate: the home upload, the work download, or the route between.
inline bool validSpeed(const std::optional<double>& value)
{
    // Reject malformed or physically implausible diagnostic values.
    return value && std::isfinite(*value) && *value > 0 && *value <= 1000000.0;
}

inline int provisionalTcpBitrate(double capacityMbps, int headroomPercent = 25)
{
    if (!std::isfinite(capacityMbps) || capacityMbps <= 0) return 0;
    const double safe = (std::min)(capacityMbps * (100 - std::clamp(headroomPercent, 10, 50)) / 100.0, 100000.0);
    if (safe < 1.0) return 0;
    return (std::max)(1, int(std::floor(safe / 5.0 + 1e-9)) * 5);
}

// Bounded opt-in forward UDP wire-rate sweep. Never exceed the lowest
// observed forward TCP capacity or 150 Mbps. Each candidate is 2 seconds
// in the existing authenticated host probe; a final repeat is required.
inline std::vector<int> udpProbeCandidatesKbps(double capacityMbps)
{
    if (!std::isfinite(capacityMbps) || capacityMbps < 5) return {};
    const int cap = int((std::min)(capacityMbps, 150.0) / 5.0) * 5000;
    std::vector<int> out;
    for (int step : {25000, 50000, 75000, 100000, 125000, 150000}) {
        out.push_back((std::min)(cap, step));
        if (out.back() == cap) break;
    }
    return out;
}

inline BottleneckVerdict analyzeBottleneck(const BottleneckInputs& raw)
{
    BottleneckInputs in = raw;
    for (auto* value : {&in.homeToWork, &in.workToHome, &in.homeUp, &in.homeDown, &in.workUp, &in.workDown}) {
        if (!validSpeed(*value)) value->reset();
    }
    BottleneckVerdict v;
    if (!in.homeToWork || !std::isfinite(*in.homeToWork) || *in.homeToWork <= 0) {
        v.text = "Couldn't reach the host; only the work end was tested.";
        return v;
    }
    const double path = *in.homeToWork;
    // TCP capacity is only a provisional estimate, not a validated UDP stream rate.
    double capacity = path;
    for (const auto& edgeSpeed : {in.homeUp, in.workDown}) {
        if (edgeSpeed && std::isfinite(*edgeSpeed) && *edgeSpeed > 0) {
            capacity = (std::min)(capacity, *edgeSpeed);
        }
    }
    v.capacityMbps = capacity;
    v.suggestedMbps = provisionalTcpBitrate(capacity);

    std::string missing;
    if (!in.homeUp && in.workDown) {
        missing = " The home end wasn't checked.";
    } else if (in.homeUp && !in.workDown) {
        missing = " The work end wasn't checked.";
    }
    if (!in.homeUp && !in.workDown) {
        v.text = "Only the home-to-work speed was measured; neither end's internet speed was checked.";
        return v;
    }

    const bool homeIsEdge = in.homeUp && (!in.workDown || *in.homeUp <= *in.workDown);
    const double edge = homeIsEdge ? *in.homeUp : *in.workDown;
    if (edge > 0 && path > 1.25 * edge) {
        v.text = "TCP path and internet measurements disagree; the lower capacity is used provisionally. Validate with a streaming test." + missing;
    } else if (path >= 0.8 * edge) {
        v.limit = homeIsEdge ? BottleneckVerdict::HomeUpload : BottleneckVerdict::WorkDownload;
        v.text = std::string(homeIsEdge ? "Home internet upload" : "Work internet download") +
                 " is the limit (" + std::to_string(std::lround(edge)) + " Mbps)." + missing;
    } else if (path < 0.5 * edge) {
        v.limit = BottleneckVerdict::Route;
        v.text = "The route between home and work is the limit (ISP routing, VPN, or work firewall throttling)." + missing;
    } else {
        v.limit = BottleneckVerdict::MostlyRoute;
        v.text = "Mostly the route between home and work, with home upload or work download close behind." + missing;
    }
    return v;
}

// One leg of the bottleneck check, as the sequence below sees it.
struct BottleneckLegResult
{
    std::optional<double> mbps;
    int httpStatus = 0;   // 0 when no HTTP status came back
};

enum class BottleneckStep { CheckingHost, WorkInternet, HomeToWork, WorkToHome, HomeInternet };

// Host answers that mean "don't test the home end": 403 not allowed, 404 older host without the
// speed-test routes, 409 a stream is active, 429 another speed test is running.
inline bool isBottleneckHostRefusal(int status)
{
    return status == 403 || status == 404 || status == 409 || status == 429;
}

struct BottleneckRun
{
    BottleneckInputs in;
    int hostRefusal = 0;           // first refusal status, 0 if none
    bool measuredNothing = false;  // stopped before any measurement traffic was sent
    bool stoppedOnBusyHint = false; // the host list said "app running" and the host didn't clear it
    bool cancelled = false;        // the caller drops the result
};

// Runs the bottleneck check's legs in order. `legs` provides cancelled(), progress(step),
// hostPreflight() -> HTTP status, cloudflareDown(), cloudflareUp(), hostDown(), hostUp() and
// hostInternet(up, down).
// A tiny host request goes first, so a host that is streaming (409) gets no measurement traffic
// and neither does the internet. Older hosts answer 404 and still get the work-end legs.
// hostBusyHint is the host list's "an app is running" flag. It is only a hint (it can be stale and
// doesn't prove a live stream), so with it set the check goes on only if the host explicitly
// admits the test (200).
template <class Legs>
BottleneckRun runBottleneckLegs(Legs& legs, bool hostBusyHint = false)
{
    BottleneckRun run;
    auto stopped = [&]() { return run.cancelled = legs.cancelled(); };
    auto refused = [&](int status) {
        if (run.hostRefusal == 0 && isBottleneckHostRefusal(status)) {
            run.hostRefusal = status;
        }
        return run.hostRefusal != 0;
    };

    if (stopped()) return run;
    legs.progress(BottleneckStep::CheckingHost);
    const int preflight = legs.hostPreflight();
    if (stopped()) return run;
    if (preflight == 409) {
        run.hostRefusal = preflight;
        run.measuredNothing = true;
        return run;
    }
    if (hostBusyHint && preflight != 200) {
        refused(preflight);
        run.stoppedOnBusyHint = true;
        run.measuredNothing = true;
        return run;
    }
    bool skipHost = refused(preflight);

    legs.progress(BottleneckStep::WorkInternet);
    run.in.workDown = legs.cloudflareDown().mbps;
    if (stopped()) return run;
    run.in.workUp = legs.cloudflareUp().mbps;
    if (stopped()) return run;

    if (!skipHost) {
        legs.progress(BottleneckStep::HomeToWork);
        const BottleneckLegResult leg = legs.hostDown();
        run.in.homeToWork = leg.mbps;
        skipHost = refused(leg.httpStatus);
        if (stopped()) return run;
    }
    if (!skipHost) {
        legs.progress(BottleneckStep::WorkToHome);
        const BottleneckLegResult leg = legs.hostUp();
        run.in.workToHome = leg.mbps;
        skipHost = refused(leg.httpStatus);
        if (stopped()) return run;
    }
    if (!skipHost) {
        legs.progress(BottleneckStep::HomeInternet);
        BottleneckLegResult up, down;
        legs.hostInternet(up, down);
        run.in.homeUp = up.mbps;
        run.in.homeDown = down.mbps;
        refused(up.httpStatus ? up.httpStatus : down.httpStatus);
    }
    return run;
}

} // namespace vibelight
