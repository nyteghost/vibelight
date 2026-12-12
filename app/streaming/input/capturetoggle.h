#pragma once

#include <cstdint>

namespace vibelight {

// What the release/grab shortcut does. A focused, captured stream releases; in every
// other case (another app in front, or our window focused but uncaptured) it grabs,
// raising the stream window first when it isn't focused.
enum class CaptureToggleAction { Release, Grab };

inline CaptureToggleAction decideCaptureToggle(bool captured, bool windowFocused)
{
    return (captured && windowFocused) ? CaptureToggleAction::Release : CaptureToggleAction::Grab;
}

// One physical press can arrive twice (the in-window key combo and the Windows system
// hotkey), so a toggle within this window of the last accepted one is ignored.
class ToggleDebounce {
public:
    static constexpr std::uint32_t kWindowMs = 300;

    bool accept(std::uint32_t nowMs)
    {
        if (m_HasLast && static_cast<std::uint32_t>(nowMs - m_LastMs) < kWindowMs) {
            return false;
        }
        m_HasLast = true;
        m_LastMs = nowMs;
        return true;
    }

private:
    bool m_HasLast = false;
    std::uint32_t m_LastMs = 0;
};

// The shortcut menu acts on button press; the matching release then lands on the stream
// window, whose click-to-resume would grab the mouse right back. Skip that one release.
class ResumeClickGuard {
public:
    static constexpr std::uint32_t kWindowMs = 1000;

    void arm(std::uint32_t nowMs)
    {
        m_Armed = true;
        m_ArmedMs = nowMs;
    }

    // True if this left-button release should not resume capture.
    bool consumeRelease(std::uint32_t nowMs)
    {
        if (!m_Armed) {
            return false;
        }
        m_Armed = false;
        return static_cast<std::uint32_t>(nowMs - m_ArmedMs) <= kWindowMs;
    }

private:
    bool m_Armed = false;
    std::uint32_t m_ArmedMs = 0;
};

}
