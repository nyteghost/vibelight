// Tests for app/streaming/vibelight_logic.h. Build and run with:
//   g++ -std=c++17 -Wall -Wextra -I app tests/logic_tests.cpp -o logic_tests && ./logic_tests

#include "streaming/vibelight_logic.h"
#include "backend/ps5discoverypolicy.h"
#include "streaming/video/upscalingpolicy.h"
#include "streaming/video/framegenerationpolicy.h"
#include "streaming/video/generatedslotcontroller.h"
#include "streaming/video/framegenerationbudget.h"
#include "streaming/video/framegenerationscheduler.h"
#include "settings/hostprofile.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

static void expectKey(char c, unsigned short vk, bool shift)
{
    unsigned short gotVk = 0;
    bool gotShift = false;
    bool ok = vibelight::asciiToKey(c, gotVk, gotShift);
    if (!ok || gotVk != vk || gotShift != shift) {
        std::printf("FAIL asciiToKey('%c' 0x%02x): got ok=%d vk=0x%02X shift=%d, want vk=0x%02X shift=%d\n",
                    (c >= 32 && c < 127) ? c : '?', (unsigned char)c, ok, gotVk, gotShift, vk, shift);
        g_failures++;
    }
}

static void testIdleSessionGuard()
{
    using vibelight::IdleSessionGuard;
    CHECK(IdleSessionGuard::idleTimeoutMs == 30u * 60u * 1000u);
    CHECK(IdleSessionGuard::responseTimeoutMs == 2u * 60u * 1000u);
    const std::uint32_t start = 1000;
    IdleSessionGuard guard(start);
    CHECK(!guard.needsPrompt(start));
    CHECK(!guard.needsPrompt(start + IdleSessionGuard::idleTimeoutMs - 1));
    guard.noteInput(start + 10000);
    CHECK(!guard.needsPrompt(start + IdleSessionGuard::idleTimeoutMs));
    const std::uint32_t deadline = start + 10000 + IdleSessionGuard::idleTimeoutMs;
    CHECK(guard.needsPrompt(deadline));
    guard.promptOpened(deadline);
    CHECK(!guard.needsPrompt(deadline));
    CHECK(guard.responseSecondsLeft(deadline) == 120u);
    guard.noteInput(deadline + 5000);
    CHECK(!guard.promptExpired(deadline + 119999));
    CHECK(guard.responseSecondsLeft(deadline + 119999) == 1u);
    CHECK(guard.promptExpired(deadline + 120000));
    guard.confirmed(deadline + 120000);
    CHECK(!guard.needsPrompt(deadline + 120000));
    CHECK(guard.needsPrompt(deadline + 120000 + IdleSessionGuard::idleTimeoutMs));
    const std::uint32_t nearWrap = 0xfffffff0u;
    IdleSessionGuard wrap(nearWrap);
    CHECK(!wrap.needsPrompt(nearWrap + IdleSessionGuard::idleTimeoutMs - 1u));
    CHECK(wrap.needsPrompt(nearWrap + IdleSessionGuard::idleTimeoutMs));
    wrap.promptOpened(nearWrap + IdleSessionGuard::idleTimeoutMs);
    CHECK(wrap.promptExpired(nearWrap + IdleSessionGuard::idleTimeoutMs +
                             IdleSessionGuard::responseTimeoutMs));
}

static void testKeys()
{
    // Letters and digits
    expectKey('a', 0x41, false);
    expectKey('z', 0x5A, false);
    expectKey('A', 0x41, true);
    expectKey('Z', 0x5A, true);
    expectKey('0', 0x30, false);
    expectKey('9', 0x39, false);

    // Shifted digits
    expectKey('!', 0x31, true);
    expectKey('@', 0x32, true);
    expectKey('#', 0x33, true);
    expectKey('(', 0x39, true);
    expectKey(')', 0x30, true);

    // Punctuation, plain and shifted
    expectKey('-', 0xBD, false);
    expectKey('_', 0xBD, true);
    expectKey('=', 0xBB, false);
    expectKey('+', 0xBB, true);
    expectKey('[', 0xDB, false);
    expectKey('{', 0xDB, true);
    expectKey(']', 0xDD, false);
    expectKey('}', 0xDD, true);
    expectKey('\\', 0xDC, false);
    expectKey('|', 0xDC, true);
    expectKey(';', 0xBA, false);
    expectKey(':', 0xBA, true);
    expectKey('\'', 0xDE, false);
    expectKey('"', 0xDE, true);
    expectKey(',', 0xBC, false);
    expectKey('<', 0xBC, true);
    expectKey('.', 0xBE, false);
    expectKey('>', 0xBE, true);
    expectKey('/', 0xBF, false);
    expectKey('?', 0xBF, true);
    expectKey('`', 0xC0, false);
    expectKey('~', 0xC0, true);

    // Whitespace
    expectKey(' ', 0x20, false);
    expectKey('\n', 0x0D, false);
    expectKey('\r', 0x0D, false);
    expectKey('\t', 0x09, false);

    // Everything printable on a US keyboard must be typeable, and nothing else should be
    for (int c = 0x20; c < 0x7F; c++) {
        unsigned short vk;
        bool shift;
        CHECK(vibelight::asciiToKey((char)c, vk, shift));
    }

    // No key for control characters and non-ASCII bytes
    unsigned short vk;
    bool shift;
    CHECK(!vibelight::asciiToKey('\0', vk, shift));
    CHECK(!vibelight::asciiToKey('\x07', vk, shift));
    CHECK(!vibelight::asciiToKey('\x7F', vk, shift));
    CHECK(!vibelight::asciiToKey((char)0xC3, vk, shift));
}

static void testAnalyzeConnection()
{
    using namespace vibelight;
    ConnectionSample s;
    s.currentMbps = 50; s.receivedMbps = 50; s.rttMs = 20; s.fps = 60;

    // Clean: same advice as the simple rule
    BitrateAdvice a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::None);
    CHECK(a.mbps == 63);

    // Network loss: back off, blame the network
    s.dropPercent = 5.0;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::Network);
    CHECK(a.mbps == 30);

    // Slow decoding with a clean network: keep the bitrate, blame the PC
    s.dropPercent = 0.0; s.avgDecodeMs = 15.0;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::Decoder);
    CHECK(a.mbps == 50);

    // Frames dropped before display with a clean network
    s.avgDecodeMs = 4.0; s.pacerDropPercent = 3.0;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::Decoder);

    // Loss wins over decoder suspicion (the network is the first thing to fix)
    s.dropPercent = 4.0;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::Network);

    // Unsteady path without loss: hold and shave 10%
    s.dropPercent = 0.0; s.pacerDropPercent = 0.0; s.rttMs = 40; s.rttVarianceMs = 25;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::Jitter);
    CHECK(a.mbps == 45);

    // Small variance next to a long ping is normal
    s.rttMs = 120; s.rttVarianceMs = 20;
    a = analyzeConnection(s);
    CHECK(a.bottleneck == Bottleneck::None);
}

static void testAutoBitrate()
{
    using vibelight::AutoBitrateController;
    AutoBitrateController c(50);
    unsigned long long t = 1000;

    // Clean at the ceiling: nothing to do
    CHECK(c.update(t += 5000, 0.0, false) == 0);

    // Heavy loss: cut to 60% right away
    CHECK(c.update(t += 5000, 5.0, false) == 30);
    // Another heavy window inside the 8 s cooldown: wait
    CHECK(c.update(t += 5000, 5.0, false) == 0);
    // After the cooldown a heavy window cuts again
    CHECK(c.update(t += 5000, 5.0, false) == 18);
    // Never below a quarter of the ceiling (12.5 -> 13 after rounding)
    for (int i = 0; i < 6; i++) c.update(t += 9000, 8.0, false);
    CHECK(c.currentMbps() >= 12.5);
    CHECK(c.currentMbps() <= 13.0);

    // Clean for a while: climbs slowly, never above the ceiling
    AutoBitrateController d(50);
    t = 1000;
    CHECK(d.update(t += 5000, 5.0, false) == 30);
    // Holds for the 60 s after a cut even if clean
    for (int i = 0; i < 10; i++) CHECK(d.update(t += 5000, 0.0, false) == 0);
    // then raises in small steps
    double raised = 0;
    for (int i = 0; i < 40 && raised == 0; i++) raised = d.update(t += 5000, 0.0, false);
    CHECK(raised > 30 && raised <= 34);
    for (int i = 0; i < 400; i++) d.update(t += 5000, 0.0, false);
    CHECK(d.currentMbps() == 50);

    // One lossy window alone doesn't cut; two in a row do
    AutoBitrateController e(50);
    t = 1000;
    CHECK(e.update(t += 5000, 2.0, false) == 0);
    CHECK(e.update(t += 5000, 2.0, false) == 40);
    // A lossy window followed by a clean one resets the streak
    AutoBitrateController f(50);
    t = 1000;
    CHECK(f.update(t += 5000, 2.0, false) == 0);
    CHECK(f.update(t += 5000, 0.0, false) == 0);
    CHECK(f.update(t += 5000, 2.0, false) == 0);

    // A decoder-bound stream is left alone
    AutoBitrateController g(50);
    t = 1000;
    CHECK(g.update(t += 5000, 6.0, true) == 0);
    CHECK(g.currentMbps() == 50);
}

static void testAutoBitrateAcknowledgment()
{
    using vibelight::AutoBitrateController;

    // The host may apply a lower value than we requested. The next
    // decision must be computed from the host's confirmed value.
    AutoBitrateController clamped(50);
    CHECK(clamped.update(6000, 5.0, false) == 30);
    clamped.syncAppliedMbps(20);
    CHECK(clamped.currentMbps() == 20);
    CHECK(clamped.update(15000, 5.0, false) == 12.5);

    // When the request fails, restore the previous confirmed bitrate so
    // subsequent cuts don't compound a change that never happened.
    AutoBitrateController rejected(50);
    CHECK(rejected.update(6000, 5.0, false) == 30);
    rejected.syncAppliedMbps(50);
    CHECK(rejected.currentMbps() == 50);
    CHECK(rejected.update(15000, 5.0, false) == 30);

    // Bad or unexpectedly high reports must not corrupt the controller.
    rejected.syncAppliedMbps(0);
    CHECK(rejected.currentMbps() == 30);
    rejected.syncAppliedMbps(100);
    CHECK(rejected.currentMbps() == 50);
}

static void testBitrate()
{
    using vibelight::suggestBitrateMbps;

    // Heavy loss: back off hard. 5% -> 60%
    CHECK(suggestBitrateMbps(50, 5.0, 20, 50) == 30);
    // Moderate loss: 80%
    CHECK(suggestBitrateMbps(50, 1.5, 20, 50) == 40);
    // The 1% and 3% boundaries belong to the stronger reduction
    CHECK(suggestBitrateMbps(50, 1.0, 20, 50) == 40);
    CHECK(suggestBitrateMbps(50, 3.0, 20, 50) == 30);
    // Just under 1%: no reduction and not clean enough to raise
    CHECK(suggestBitrateMbps(50, 0.9, 20, 50) == 50);

    // Clean and saturated: raise by 25%
    CHECK(suggestBitrateMbps(40, 0.0, 10, 40) == 50);
    CHECK(suggestBitrateMbps(40, 0.2, 29, 33) == 50); // 33 >= 80% of 40
    // Unknown round-trip time still counts as fine
    CHECK(suggestBitrateMbps(40, 0.0, 0, 40) == 50);

    // Clean but the stream isn't using its bitrate: leave alone
    CHECK(suggestBitrateMbps(40, 0.0, 10, 20) == 40);
    // Clean but slow round trip: leave alone
    CHECK(suggestBitrateMbps(40, 0.0, 30, 40) == 40);
    // Not quite clean: leave alone
    CHECK(suggestBitrateMbps(40, 0.3, 10, 40) == 40);

    // Raised value is capped at 150 Mbps
    CHECK(suggestBitrateMbps(140, 0.0, 10, 140) == 150);
    CHECK(suggestBitrateMbps(150, 0.0, 10, 150) == 150);

    // Never below 5 Mbps
    CHECK(suggestBitrateMbps(6, 10.0, 10, 6) == 5);
    CHECK(suggestBitrateMbps(2, 0.0, 10, 0) == 5);

    // Rounds to whole Mbps
    CHECK(suggestBitrateMbps(25, 5.0, 10, 25) == 15);   // 15.0
    CHECK(suggestBitrateMbps(33, 1.5, 10, 33) == 26);   // 26.4 -> 26
    CHECK(suggestBitrateMbps(35, 1.5, 10, 35) == 28);   // 28.0
}

static void testHotkey()
{
    using vibelight::sanitizeMenuHotkey;

    CHECK(sanitizeMenuHotkey("H") == 'H');
    CHECK(sanitizeMenuHotkey("h") == 'H');
    CHECK(sanitizeMenuHotkey("t") == 'T');
    CHECK(sanitizeMenuHotkey("Y") == 'Y');

    // Anything invalid falls back to H
    CHECK(sanitizeMenuHotkey("") == 'H');
    CHECK(sanitizeMenuHotkey("HH") == 'H');
    CHECK(sanitizeMenuHotkey("1") == 'H');
    CHECK(sanitizeMenuHotkey("!") == 'H');

    // Letters already used by other actions are refused
    const char* taken = "QZXSMCDVLEKU";
    for (const char* p = taken; *p != '\0'; p++) {
        CHECK(sanitizeMenuHotkey(std::string(1, *p)) == 'H');
        CHECK(sanitizeMenuHotkey(std::string(1, (char)(*p - 'A' + 'a'))) == 'H');
    }

    // The offered letters and the taken letters never overlap, and together they are the alphabet
    int offered = 0;
    for (const char* p = vibelight::menuHotkeyChoices(); *p != '\0'; p++) {
        offered++;
        CHECK(std::string(taken).find(*p) == std::string::npos);
    }
    CHECK(offered + (int)std::string(taken).size() == 26);
}

static void testHostProfileBounds()
{
    using vibelight::HostProfile;
    CHECK(HostProfile().valid());
    CHECK((HostProfile{256, 8192, 10, 500, false}.valid()));
    CHECK((HostProfile{8192, 256, 9999, 150000, true}.valid()));
    CHECK(!(HostProfile{255, 1080, 60, 20000, false}.valid()));
    CHECK(!(HostProfile{1920, 8193, 60, 20000, false}.valid()));
    CHECK(!(HostProfile{1920, 1080, 0, 20000, false}.valid()));
    CHECK(!(HostProfile{1920, 1080, 10000, 20000, false}.valid()));
    CHECK(!(HostProfile{1920, 1080, 60, 499, false}.valid()));
    CHECK(!(HostProfile{1920, 1080, 60, 150001, false}.valid()));
    CHECK(vibelight::MaxProfileBitrateKbps == 150000);
}

static void testIntervalGate()
{
    using vibelight::IntervalGate;
    IntervalGate gate(10);
    CHECK(gate.due(1000));          // first call always runs
    CHECK(!gate.due(1000));
    CHECK(!gate.due(1009));
    CHECK(gate.due(1010));
    CHECK(!gate.due(1015));
    CHECK(gate.due(1100));          // a long gap runs once, not to catch up
    CHECK(!gate.due(1101));
    IntervalGate wrap(10);
    CHECK(wrap.due(0xfffffffau));
    CHECK(!wrap.due(0xffffffffu));
    CHECK(wrap.due(4u));            // SDL_GetTicks() wrapped
}

static void testClipboardChangeGate()
{
    using vibelight::ClipboardChangeGate;
    // Before SDL has reported any clipboard event: first read at once, then a slow fallback poll.
    ClipboardChangeGate gate(2000);
    CHECK(gate.shouldRead(100));
    gate.markRead(100);
    CHECK(!gate.shouldRead(600));
    CHECK(!gate.shouldRead(2099));
    CHECK(gate.shouldRead(2100));
    gate.markRead(2100);
    // A change event means a read on the next pass...
    gate.noteChanged();
    CHECK(gate.shouldRead(2101));
    gate.markRead(2101);
    // ...and from then on, only events trigger reads; no more polling.
    CHECK(!gate.shouldRead(2102));
    CHECK(!gate.shouldRead(60000));
    gate.noteChanged();
    CHECK(gate.shouldRead(60001));
    gate.markRead(60001);
    CHECK(!gate.shouldRead(120000));
}

static void testClipboardPullBackoff()
{
    using vibelight::ClipboardPullBackoff;
    ClipboardPullBackoff backoff(2000, 8000);
    CHECK(backoff.intervalMs() == 2000);
    backoff.noteUnchanged();
    CHECK(backoff.intervalMs() == 4000);
    backoff.noteUnchanged();
    CHECK(backoff.intervalMs() == 8000);
    backoff.noteUnchanged();
    CHECK(backoff.intervalMs() == 8000);   // capped
    backoff.noteActivity();                 // host changed, or we copied something
    CHECK(backoff.intervalMs() == 2000);
}

static bool sameSteps(const std::vector<vibelight::TypingStep>& got, const std::vector<vibelight::TypingStep>& want)
{
    if (got.size() != want.size()) return false;
    for (size_t i = 0; i < got.size(); i++) {
        if (got[i].kind != want[i].kind || got[i].vk != want[i].vk || got[i].shift != want[i].shift ||
            got[i].text != want[i].text) {
            return false;
        }
    }
    return true;
}

static void testPlanKeyTyping()
{
    using vibelight::TypingStep;
    using vibelight::planKeyTyping;
    const auto key = [](unsigned short vk, bool shift) { return TypingStep{TypingStep::Key, vk, shift, {}}; };
    const auto text = [](const char* utf8) { return TypingStep{TypingStep::Text, 0, false, utf8}; };

    CHECK(planKeyTyping("", 0).empty());
    const char ab[] = "aB";
    CHECK(sameSteps(planKeyTyping(ab, 2), {key(0x41, false), key(0x42, true)}));
    // CRLF is one Enter press
    const char crlf[] = "a\r\nb";
    CHECK(sameSteps(planKeyTyping(crlf, 4), {key(0x41, false), key(0x0D, false), key(0x42, false)}));
    // Non-ASCII characters are sent whole (2-4 byte UTF-8 sequences), never split
    const char accent[] = "e\xC3\xA9!";
    CHECK(sameSteps(planKeyTyping(accent, 4), {key(0x45, false), text("\xC3\xA9"), key(0x31, true)}));
    const char emoji[] = "\xF0\x9F\x98\x80";
    CHECK(sameSteps(planKeyTyping(emoji, 4), {text("\xF0\x9F\x98\x80")}));
    // A control character with no key is sent as text
    const char bell[] = "\x07";
    CHECK(sameSteps(planKeyTyping(bell, 1), {text("\x07")}));
}

static void testRateMeterWarmup()
{
    vibelight::RateMeter m(1000, 1000);
    m.add(10000000, 1500);   // inside the warm-up: ignored
    m.add(6000000, 3000);
    m.add(6000000, 4000);
    auto r = m.mbps(4000);   // 12e6 bytes over the 2 s after warm-up
    CHECK(r.has_value());
    CHECK(r && std::fabs(*r - 48.0) < 0.01);
}

static void testRateMeterFallback()
{
    vibelight::RateMeter m(1000, 1000);
    m.add(1000000, 1500);    // only warm-up bytes: use all bytes over the whole window
    auto r = m.mbps(3000);
    CHECK(r.has_value());
    CHECK(r && std::fabs(*r - 4.0) < 0.01);
}

static void testRateMeterNoBytes()
{
    vibelight::RateMeter m(1000, 1000);
    CHECK(!m.mbps(7000).has_value());
    m.add(1000, 1500);
    CHECK(!m.mbps(1000).has_value());   // empty window
}

// Stands in for SpeedTester: records which legs ran, in order.
struct FakeBottleneckLegs
{
    std::vector<std::string> calls;
    std::vector<vibelight::BottleneckStep> steps;
    int preflightStatus = 200;
    int hostDownStatus = 200;
    bool cancelAfterPreflight = false;
    bool cancelFlag = false;

    bool cancelled() const { return cancelFlag; }
    void progress(vibelight::BottleneckStep step) { steps.push_back(step); }
    int hostPreflight()
    {
        calls.push_back("preflight");
        cancelFlag = cancelAfterPreflight;
        return preflightStatus;
    }
    vibelight::BottleneckLegResult leg(const char* name, int status, double mbps)
    {
        calls.push_back(name);
        vibelight::BottleneckLegResult r;
        r.httpStatus = status;
        if (status == 200) r.mbps = mbps;
        return r;
    }
    vibelight::BottleneckLegResult cloudflareDown() { return leg("cloudflare-down", 200, 480); }
    vibelight::BottleneckLegResult cloudflareUp() { return leg("cloudflare-up", 200, 95); }
    vibelight::BottleneckLegResult hostDown() { return leg("host-down", hostDownStatus, 42); }
    vibelight::BottleneckLegResult hostUp() { return leg("host-up", 200, 88); }
    void hostInternet(vibelight::BottleneckLegResult& up, vibelight::BottleneckLegResult& down)
    {
        up = leg("host-internet", 200, 45);
        down.httpStatus = 200;
        down.mbps = 310;
    }
};

static void testBottleneckBusyHostSendsNoMeasurementTraffic()
{
    FakeBottleneckLegs legs;
    legs.preflightStatus = 409;
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK(legs.calls == std::vector<std::string>{"preflight"});   // no Cloudflare, no host legs
    CHECK(run.hostRefusal == 409);
    CHECK(run.measuredNothing);
    CHECK(!run.cancelled);
    CHECK(!run.in.workDown && !run.in.workUp && !run.in.homeToWork && !run.in.homeUp);
}

static void testBottleneckOlderHostStillTestsWorkEnd()
{
    FakeBottleneckLegs legs;
    legs.preflightStatus = 404;   // host without the speed-test routes
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK((legs.calls == std::vector<std::string>{"preflight", "cloudflare-down", "cloudflare-up"}));
    CHECK(run.hostRefusal == 404);
    CHECK(!run.measuredNothing);
    CHECK(run.in.workDown && *run.in.workDown == 480);
    CHECK(!run.in.homeToWork);
}

static void testBottleneckIdleHostRunsEveryLegInOrder()
{
    FakeBottleneckLegs legs;
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK((legs.calls == std::vector<std::string>{"preflight", "cloudflare-down", "cloudflare-up",
                                                  "host-down", "host-up", "host-internet"}));
    CHECK(run.hostRefusal == 0);
    CHECK(run.in.homeToWork && run.in.workToHome && run.in.homeUp && run.in.homeDown);
    CHECK(legs.steps.front() == vibelight::BottleneckStep::CheckingHost);
    CHECK(legs.steps.back() == vibelight::BottleneckStep::HomeInternet);
}

static void testBottleneckStreamStartingMidTestStopsHostLegs()
{
    FakeBottleneckLegs legs;
    legs.hostDownStatus = 409;   // a stream began after the preflight
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK((legs.calls == std::vector<std::string>{"preflight", "cloudflare-down", "cloudflare-up", "host-down"}));
    CHECK(run.hostRefusal == 409);
    CHECK(!run.measuredNothing);
}

static void testBottleneckCancelAfterPreflightSendsNothingMore()
{
    FakeBottleneckLegs legs;
    legs.cancelAfterPreflight = true;
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK(legs.calls == std::vector<std::string>{"preflight"});
    CHECK(run.cancelled);
}

static void testBottleneckUnreachablePreflightKeepsOldBehaviour()
{
    FakeBottleneckLegs legs;
    legs.preflightStatus = 0;   // network error: the host legs report it, as before
    const auto run = vibelight::runBottleneckLegs(legs);
    CHECK(legs.calls.size() == 6);
    CHECK(run.hostRefusal == 0);
}

// The host list says an app is running (currentGameId != 0). That is a hint, not proof of a live
// stream, so only an explicit OK from the host lets the check go on.
static void testBottleneckBusyHintWithoutConfirmationSendsNothing()
{
    for (int status : {0, 404, 403, 429, 500}) {
        FakeBottleneckLegs legs;
        legs.preflightStatus = status;
        const auto run = vibelight::runBottleneckLegs(legs, true);
        CHECK(legs.calls == std::vector<std::string>{"preflight"});
        CHECK(run.measuredNothing);
        CHECK(run.stoppedOnBusyHint);
        CHECK(!run.cancelled);
    }
}

static void testBottleneckBusyHintWith409IsARealRefusal()
{
    FakeBottleneckLegs legs;
    legs.preflightStatus = 409;
    const auto run = vibelight::runBottleneckLegs(legs, true);
    CHECK(legs.calls == std::vector<std::string>{"preflight"});
    CHECK(run.hostRefusal == 409);
    CHECK(!run.stoppedOnBusyHint);   // the host said so; the hint wasn't needed
}

static void testBottleneckStaleBusyHintClearedByHost()
{
    FakeBottleneckLegs legs;   // preflight 200: the host admits the test, so the hint was stale
    const auto run = vibelight::runBottleneckLegs(legs, true);
    CHECK(legs.calls.size() == 6);
    CHECK(!run.stoppedOnBusyHint);
    CHECK(!run.measuredNothing);
}

static void testBottleneckNoBusyHintKeepsOlderHostFallbacks()
{
    for (int status : {0, 404, 403, 429}) {
        FakeBottleneckLegs legs;
        legs.preflightStatus = status;
        const auto run = vibelight::runBottleneckLegs(legs, false);
        CHECK(legs.calls.size() >= 3);   // the work-end legs still run
        CHECK(legs.calls[1] == "cloudflare-down");
        CHECK(!run.stoppedOnBusyHint);
    }
}

static void testBottleneckHomeUpload()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 42; in.homeUp = 45; in.workDown = 480;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::HomeUpload);
    CHECK(v.text == "Home internet upload is the limit (45 Mbps).");
    CHECK(v.suggestedMbps == 30);
    // A tie names the home upload
    in.homeUp = 100; in.workDown = 100; in.homeToWork = 90;
    CHECK(vibelight::analyzeBottleneck(in).limit == vibelight::BottleneckVerdict::HomeUpload);
}

static void testBottleneckWorkDownload()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 90; in.homeUp = 900; in.workDown = 100;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::WorkDownload);
    CHECK(v.text == "Work internet download is the limit (100 Mbps).");
    CHECK(v.suggestedMbps == 65);
}

static void testBottleneckRoute()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 20; in.homeUp = 500; in.workDown = 500;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::Route);
    CHECK(v.text == "The route between home and work is the limit (ISP routing, VPN, or work firewall throttling).");
    CHECK(v.suggestedMbps == 15);
}

static void testBottleneckMostlyRoute()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 300; in.homeUp = 500; in.workDown = 900;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::MostlyRoute);
    CHECK(v.text == "Mostly the route between home and work, with home upload or work download close behind.");
    CHECK(v.suggestedMbps == 225);
}

static void testBottleneckSlowPathStillSuggests()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 5; in.homeUp = 500; in.workDown = 500;
    CHECK(vibelight::analyzeBottleneck(in).suggestedMbps == 1);   // measured but under 6.67 Mbps: minimum useful value
    in.homeToWork = 7;
    CHECK(vibelight::analyzeBottleneck(in).suggestedMbps == 5);
}

static void testBottleneckNoPath()
{
    vibelight::BottleneckInputs in;
    in.workDown = 500;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::NotMeasured);
    CHECK(v.suggestedMbps == 0);
    CHECK(v.text == "Couldn't reach the host; only the work end was tested.");
}

static void testBottleneckOneEdgeMissing()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 40; in.workDown = 45;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::WorkDownload);
    CHECK(v.text == "Work internet download is the limit (45 Mbps). The home end wasn't checked.");
    in = vibelight::BottleneckInputs();
    in.homeToWork = 40; in.homeUp = 45;
    v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::HomeUpload);
    CHECK(v.text == "Home internet upload is the limit (45 Mbps). The work end wasn't checked.");
}

static void testBottleneckNoEdges()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 52;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.limit == vibelight::BottleneckVerdict::NotMeasured);
    CHECK(v.text == "Only the home-to-work speed was measured; neither end's internet speed was checked.");
    CHECK(v.suggestedMbps == 35);
}

static void testBottleneckConflictingMeasurements()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 881.1; in.homeUp = 372.4; in.workDown = 901.5;
    auto v = vibelight::analyzeBottleneck(in);
    CHECK(v.suggestedMbps == 275);
    CHECK(v.text.find("disagree") != std::string::npos);
    in.homeToWork = 0;
    CHECK(vibelight::analyzeBottleneck(in).suggestedMbps == 0);
}

static void testBottleneckHeadroomAndInvalidEdges()
{
    vibelight::BottleneckInputs in;
    in.homeToWork = 881.1; in.homeUp = 372.4; in.workDown = 901.5;
    auto verdict = vibelight::analyzeBottleneck(in);
    CHECK(verdict.capacityMbps == 372.4);
    CHECK(vibelight::provisionalTcpBitrate(verdict.capacityMbps, 25) == 275);
    CHECK(vibelight::provisionalTcpBitrate(verdict.capacityMbps, 50) == 185);
    CHECK(vibelight::provisionalTcpBitrate(verdict.capacityMbps, 10) == 335);
    CHECK(vibelight::provisionalTcpBitrate(verdict.capacityMbps, -20) == 335);
    CHECK(vibelight::provisionalTcpBitrate(0.5, 25) == 0);
    in.homeUp = std::nan(""); in.workDown = 100;
    verdict = vibelight::analyzeBottleneck(in);
    CHECK(verdict.capacityMbps == 100);
    CHECK(verdict.text.find("home end wasn't checked") != std::string::npos);
    in.homeUp = -5; in.workDown = 0;
    CHECK(vibelight::analyzeBottleneck(in).limit == vibelight::BottleneckVerdict::NotMeasured);
    in.homeToWork = std::nan("");
    CHECK(vibelight::analyzeBottleneck(in).suggestedMbps == 0);
}

static void testUdpProbeCandidates()
{
    CHECK(vibelight::udpProbeCandidatesKbps(4.9).empty());
    CHECK(vibelight::udpProbeCandidatesKbps(std::nan("")).empty());
    CHECK(vibelight::udpProbeCandidatesKbps(6) == std::vector<int>({5000}));
    CHECK(vibelight::udpProbeCandidatesKbps(81) == std::vector<int>({25000, 50000, 75000, 80000}));
    CHECK(vibelight::udpProbeCandidatesKbps(900) == std::vector<int>({25000, 50000, 75000, 100000, 125000, 150000}));
}

static void testPs5DiscoveryParsing()
{
    using vibelight::Ps5DiscoveryState;
    using vibelight::parsePs5Discovery;
    CHECK(parsePs5Discovery("HTTP/1.1 200 OK\nDevice-Discovery-Protocol-Version: 00030010\n") == Ps5DiscoveryState::Ready);
    CHECK(parsePs5Discovery("HTTP/1.1 620 Standby\r\ndevice-discovery-protocol-version:00030010\r\n") == Ps5DiscoveryState::Standby);
    CHECK(parsePs5Discovery("HTTP/1.1 200 OK\n") == Ps5DiscoveryState::Unknown);
    CHECK(parsePs5Discovery("HTTP/1.1 200 OK\ndevice-discovery-protocol-version:00020020\n") == Ps5DiscoveryState::Unknown);
    CHECK(parsePs5Discovery("HTTP/1.1 200 OK\ndevice-discovery-protocol-version:00030010\ndevice-discovery-protocol-version:00020020\n") == Ps5DiscoveryState::Unknown);
    CHECK(parsePs5Discovery("HTTP/1.1 2000 OK\ndevice-discovery-protocol-version:00030010\n") == Ps5DiscoveryState::Unknown);
    CHECK(parsePs5Discovery(std::string(2049, 'x')) == Ps5DiscoveryState::Unknown);
}

static void testExperimentalUpscalingPolicy()
{
    using vibelight::UpscalingMode;
    using vibelight::upscalingMode;
    CHECK(upscalingMode(0, 1280, 720, 1920, 1080, false) == UpscalingMode::Off);
    CHECK(upscalingMode(1, 1280, 720, 1920, 1080, false) == UpscalingMode::Quality);
    CHECK(upscalingMode(2, 1280, 720, 1920, 1080, false) == UpscalingMode::Sharp);
    CHECK(upscalingMode(1, 1920, 1080, 1920, 1080, false) == UpscalingMode::Off);
    CHECK(upscalingMode(1, 1920, 1080, 1280, 720, false) == UpscalingMode::Off);
    CHECK(upscalingMode(1, 1280, 720, 1920, 1080, true) == UpscalingMode::Off);
    CHECK(upscalingMode(3, 1280, 720, 1920, 1080, false) == UpscalingMode::Off);
    CHECK(upscalingMode(2, 0, 720, 1920, 1080, false) == UpscalingMode::Off);
}

static void testNeuralUpscalingBudget()
{
    using Budget = vibelight::NeuralUpscalingBudget;
    using Reason = Budget::Reason;
    Budget cpu;
    for (int i = 0; i < 30; ++i)
        CHECK(cpu.observe(60, 10000, 10000, true) == Reason::WithinBudget);
    for (int i = 0; i < 11; ++i)
        CHECK(cpu.observe(60, 6000, 0, false) == Reason::WithinBudget);
    CHECK(cpu.observe(60, 6000, 0, false) == Reason::Submission);
    cpu.interrupt();
    CHECK(cpu.observe(60, 1, 1, true) == Reason::Submission);
    Budget gpu;
    for (int i = 0; i < 30; ++i) gpu.observe(60, 1, 0, false);
    for (int i = 0; i < 40; ++i)
        CHECK(gpu.observe(60, 1, 10000, false) == Reason::WithinBudget);
    for (int i = 0; i < 11; ++i)
        CHECK(gpu.observe(60, 1, 10000, true) == Reason::WithinBudget);
    CHECK(gpu.observe(60, 1, 10000, false) == Reason::WithinBudget);
    for (int i = 0; i < 11; ++i)
        CHECK(gpu.observe(60, 1, 10000, true) == Reason::WithinBudget);
    CHECK(gpu.observe(60, 1, 10000, true) == Reason::GpuPassEstimate);
    Budget transient;
    for (int i = 0; i < 30; ++i) transient.observe(30, 1, 0, false);
    for (int i = 0; i < 100; ++i)
        CHECK(transient.observe(30, 6000, 10000, true) == Reason::WithinBudget);
    for (int i = 0; i < 11; ++i)
        CHECK(transient.observe(30, 20000, 0, false) == Reason::WithinBudget);
    transient.interrupt();
    CHECK(transient.observe(30, 20000, 0, false) == Reason::WithinBudget);
}

static void testFrameGenerationPlan()
{
    using namespace vibelight::framegen;
    CHECK(eligible(2,60,120,1280,720,false,false));
    CHECK(eligible(3,40,120,1280,720,false,false));
    CHECK(eligible(4,30,120,1280,720,false,false));
    CHECK(!eligible(2,60,144,1280,720,false,false));
    CHECK(!eligible(2,60,120,1920,1080,false,false));
    CHECK(!eligible(2,60,120,1280,720,true,false));
    CHECK(!eligible(2,60,120,1280,720,false,true));
    Source a{41,100000,7}, b{42,116666,7};
    auto p=plan(a,b,2,16666,116666,1000,false);
    CHECK(p.count==1 && p.targetUs[0]==124999 && p.phase[0]==0.5f);
    p=plan(a,b,4,16666,116666,1000,false);
    CHECK(p.count==3 && p.targetUs[0]==120832 && p.targetUs[2]==129165);
    p=plan(a,b,4,16666,124000,1000,false);
    CHECK(p.count==1 && p.phase[0]==0.75f);
    CHECK(!plan(a,b,2,16666,125000,1000,false).count);
    CHECK(!plan(a,b,2,16666,116666,1000,true).count);
    b.id=43;CHECK(!plan(a,b,2,16666,116666,1000,false).count);
    b.id=42;b.epoch=8;CHECK(!plan(a,b,2,16666,116666,1000,false).count);
    b.epoch=7;b.timeUs=140000;CHECK(!plan(a,b,2,16666,116666,1000,false).count);
}

static void testGeneratedSlotController()
{
    using namespace vibelight::framegen;
    using Controller=GeneratedSlotController;
    Controller c;
    Source a{41,100000,7},b{42,116666,7};
    CHECK(c.startPair(a,b,4,16666,false));
    CHECK(c.counters().planned==3);
    CHECK(!c.startPair(a,b,4,16666,false));
    auto d=c.take(116666,1000,500,133332,1500,false);
    CHECK(!d.ticket.token && d.wakeUs==119332);
    d=c.take(119332,1000,500,133332,1500,false);
    CHECK(d.ticket.token && d.ticket.targetUs==120832 && d.ticket.phase==0.25f);
    auto token=d.ticket.token;
    CHECK(!c.take(119400,1000,500,133332,1500,false).ticket.token);
    CHECK(c.authorize(token,120800,133332,1500,false));
    CHECK(c.finish(token,Controller::Result::Accepted));
    CHECK(!c.finish(token,Controller::Result::Accepted));
    d=c.take(124500,1000,500,133332,1500,false);
    CHECK(!d.ticket.token && d.wakeUs==127665); // midpoint late
    d=c.take(127665,1000,500,133332,1500,false);
    CHECK(d.ticket.token && d.ticket.phase==0.75f);
    CHECK(!c.authorize(d.ticket.token,128000,133332,1500,true));
    CHECK(!c.finish(d.ticket.token,Controller::Result::Accepted));
    CHECK(c.counters().accepted==1 && c.counters().late==1 &&
          c.counters().realPriority==1 && c.counters().issued==2);
    a=b;b={43,133332,7};
    CHECK(c.startPair(a,b,2,16666,false));
    CHECK(!c.take(133332,0,500,149998,1500,false).ticket.token);
    CHECK(c.counters().unsafeBudget==1);
    a=b;b={44,149998,7};
    CHECK(c.startPair(a,b,2,16666,false));
    d=c.take(156831,1000,500,166664,1500,false);
    CHECK(d.ticket.token);
    CHECK(c.authorize(d.ticket.token,157000,166664,1500,false));
    CHECK(c.finish(d.ticket.token,Controller::Result::Failed));
    a=b;b={45,166664,7};
    CHECK(c.startPair(a,b,2,16666,false));
    CHECK(!c.take(166664,1000,500,170000,1500,false).ticket.token);
    CHECK(c.counters().realPriority==2);
    a=b;b={46,183330,7};
    CHECK(c.startPair(a,b,4,16666,false));
    c.resetEpoch();
    CHECK(c.counters().cancelled==3);
    CHECK(!c.take(184000,1000,500,199996,1500,false).ticket.token);
    CHECK(c.startPair(a,b,2,16666,false));
    d=c.take(190163,1000,500,199996,1500,false);
    CHECK(d.ticket.token);
    CHECK(!c.authorize(d.ticket.token,191664,199996,1500,false));
    CHECK(c.counters().late==2);
    CHECK(c.counters().failed==1);
    const auto& stats=c.counters();
    CHECK(stats.planned==stats.accepted+stats.failed+stats.late+
          stats.realPriority+stats.unsafeBudget+stats.cancelled);
    CHECK(!c.startPair({46,183330,7},{48,199996,7},2,16666,false));
    CHECK(!c.startPair({48,199996,7},{49,216662,8},2,16666,false));
    CHECK(!c.startPair({1,100000,9},{2,116666,9},2,16666,true));
}

static void testFrameGenerationBudget()
{
    using namespace vibelight::framegen;
    WorkBudget budget;budget.reset(7);
    CHECK(!budget.estimate(100000).valid);
    for(uint64_t i=1;i<=4;i++){
        CHECK(budget.observe({WorkKind::Pair,7,100000+i,2000},101000));
        CHECK(budget.observe({WorkKind::Phase,7,100000+i,1000},101000));
    }
    auto e=budget.estimate(101000);
    CHECK(e.valid&&e.pairUs==2750&&e.phaseUs==1500);
    CHECK(budget.allows(101000,16666,4,6000));
    CHECK(!budget.allows(101000,16666,4,11000));
    CHECK(!budget.allows(101000,16666,4,0));
    CHECK(!budget.observe({WorkKind::Pair,6,101001,1},101001));
    CHECK(!budget.observe({WorkKind::Pair,7,100004,1},101001));
    CHECK(!budget.observe({WorkKind::Pair,7,101002,1},101001));
    CHECK(budget.observe({WorkKind::Phase,7,102000,4000},102000));
    CHECK(!budget.allows(102000,16666,4,1000));
    CHECK(!budget.estimate(700000).valid);
    budget.reset(8);
    CHECK(!budget.observe({WorkKind::Pair,7,700001,100},700001));
    CHECK(!budget.estimate(700001).valid);
}

static void testGeneratedSchedulerWindow()
{
    using namespace vibelight::framegen;
    RealAnchor a{41,100000,true},b{42,116666,true};
    auto w=schedulerWindow(a,b,4,16666,101000,116000,1000,1000);
    CHECK(w.count==3&&w.targets[0]==104166&&w.targets[2]==112499);
    CHECK(w.phases[0]==0.25f&&w.phases[2]==0.75f);
    w=schedulerWindow(a,b,4,16666,107500,114000,1000,2000);
    CHECK(w.count==0); // early slots late, last overlaps real guard
    w=schedulerWindow(a,b,4,16666,107500,116000,1000,1000);
    CHECK(w.count==1&&w.targets[0]==112499);
    CHECK(!schedulerWindow(a,b,2,16666,101000,108000,1000,1000).count);
    CHECK(!schedulerWindow(a,b,2,16666,101000,116000,0,1000).count);
    CHECK(!schedulerWindow(a,b,2,16666,101000,116000,1000,0).count);
    b.id=43;CHECK(!schedulerWindow(a,b,4,16666,101000,116000,1000,1000).count);
    b.id=42;b.valid=false;CHECK(!schedulerWindow(a,b,4,16666,101000,116000,1000,1000).count);
    a={UINT32_MAX,100000,true};b={0,116666,true};
    CHECK(schedulerWindow(a,b,2,16666,101000,116000,1000,1000).count==1);
}

int main()
{
    testUdpProbeCandidates();
    testBottleneckHeadroomAndInvalidEdges();
    testPs5DiscoveryParsing();
    testNeuralUpscalingBudget();
    testExperimentalUpscalingPolicy();
    CHECK(vibelight::tinyNeuralEligible(1280,720,1920,1080,60,false,1));
    CHECK(vibelight::tinyNeuralEligible(1920,1080,3840,2160,60,false,2));
    CHECK(!vibelight::tinyNeuralEligible(1920,1080,2000,1125,60,false,1));
    CHECK(!vibelight::tinyNeuralEligible(1280,720,1920,1080,120,false,1));
    CHECK(!vibelight::tinyNeuralEligible(1280,720,1920,1080,60,true,1));
    CHECK(!vibelight::tinyNeuralEligible(1280,720,1920,1080,60,false,0));
    CHECK(vibelight::neuralUpscalingEligible(1280, 720, 1920, 1080, 60));
    CHECK(vibelight::neuralUpscalingEligible(1920, 1080, 3840, 2160, 60));
    CHECK(!vibelight::neuralUpscalingEligible(1920, 1080, 3840, 2160, 120));
    CHECK(!vibelight::neuralUpscalingEligible(2560, 1440, 3840, 2160, 60));
    CHECK(!vibelight::neuralUpscalingEligible(1280, 720, 3840, 2160, 60));
    CHECK(!vibelight::neuralUpscalingEligible(1920, 1080, 1920, 1080, 60));
    CHECK(!vibelight::neuralUpscalingEligible(-1, 720, 1920, 1080, 60));
    testGeneratedSchedulerWindow();
    testFrameGenerationBudget();
    testGeneratedSlotController();
    testFrameGenerationPlan();
    testBottleneckConflictingMeasurements();
    testHostProfileBounds();
    testKeys();
    testIdleSessionGuard();
    testBitrate();
    testAutoBitrate();
    testAutoBitrateAcknowledgment();
    testAnalyzeConnection();
    testHotkey();
    testIntervalGate();
    testClipboardChangeGate();
    testClipboardPullBackoff();
    testPlanKeyTyping();
    testRateMeterWarmup();
    testRateMeterFallback();
    testRateMeterNoBytes();
    testBottleneckBusyHostSendsNoMeasurementTraffic();
    testBottleneckOlderHostStillTestsWorkEnd();
    testBottleneckIdleHostRunsEveryLegInOrder();
    testBottleneckStreamStartingMidTestStopsHostLegs();
    testBottleneckCancelAfterPreflightSendsNothingMore();
    testBottleneckUnreachablePreflightKeepsOldBehaviour();
    testBottleneckBusyHintWithoutConfirmationSendsNothing();
    testBottleneckBusyHintWith409IsARealRefusal();
    testBottleneckStaleBusyHintClearedByHost();
    testBottleneckNoBusyHintKeepsOlderHostFallbacks();
    testBottleneckHomeUpload();
    testBottleneckWorkDownload();
    testBottleneckRoute();
    testBottleneckMostlyRoute();
    testBottleneckSlowPathStillSuggests();
    testBottleneckNoPath();
    testBottleneckOneEdgeMissing();
    testBottleneckNoEdges();

    if (g_failures == 0) {
        std::printf("All logic tests passed\n");
        return 0;
    }
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
}
