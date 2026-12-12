#include "streaming/input/capturetoggle.h"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace vibelight;

    // Only a focused, captured stream releases; everything else grabs (and raises).
    assert(decideCaptureToggle(true, true) == CaptureToggleAction::Release);
    assert(decideCaptureToggle(false, true) == CaptureToggleAction::Grab);
    assert(decideCaptureToggle(true, false) == CaptureToggleAction::Grab);
    assert(decideCaptureToggle(false, false) == CaptureToggleAction::Grab);

    // One key press seen twice (in-window combo + system hotkey) toggles once.
    ToggleDebounce debounce;
    assert(debounce.accept(1000));
    assert(!debounce.accept(1000));
    assert(!debounce.accept(1299));
    assert(debounce.accept(1300));
    // Tick counter wrap-around still debounces.
    ToggleDebounce wrap;
    assert(wrap.accept(0xFFFFFF00u));
    assert(!wrap.accept(0x00000010u));
    assert(wrap.accept(0x00000200u));

    // The release that ends a menu click must not resume capture, but only once.
    ResumeClickGuard guard;
    assert(!guard.consumeRelease(500)); // not armed
    guard.arm(1000);
    assert(guard.consumeRelease(1200));
    assert(!guard.consumeRelease(1250)); // one-shot
    // A deliberate click long after the menu action still resumes.
    guard.arm(2000);
    assert(!guard.consumeRelease(3001));
    assert(!guard.consumeRelease(3002));

    std::puts("Capture toggle tests passed");
}
