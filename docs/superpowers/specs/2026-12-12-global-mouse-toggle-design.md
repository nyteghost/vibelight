# Release/grab mouse from anywhere — short design

Date: 2026-12-12. Approved by the owner in chat ("Yes, build it"). Branch `feat/global-mouse-toggle`.

## Why
The owner streams from a Windows work PC into a home host. They want one shortcut (Ctrl+Alt+Shift+Z) that
flips between controlling the host through the stream and using the work PC, with no clicking.
Today the shortcut only reaches Vibelight while the stream window has keyboard focus, so getting back
into the stream needs a click. Also, choosing "Release/grab mouse" in the shortcut menu leaves the mouse
locked.

## Goals
- Windows: while a stream runs, Ctrl+Alt+Shift+Z works system-wide.
  - In another app (stream window not focused): raise the stream window and capture input.
  - In the stream and captured: release, as today.
  - In the stream and not captured: capture.
- The menu's "Release/grab mouse" actually releases: the end of the menu click must not trigger the
  stream window's click-to-resume.
- No change on other platforms beyond the menu fix and the shared toggle decision.

## Non-goals
- Configurable key combination. Other shortcuts going system-wide.

## Anti-goals
- Holding the hotkey while no stream runs, or after the stream ends.
- Double toggles: one press must never release and then re-grab.
- Swallowing a deliberate click into the stream that comes well after a menu action.

## Approaches
1. **Chosen:** `RegisterHotKey` on the stream window's HWND, `SDL_SetWindowsMessageHook` to see
   `WM_HOTKEY`, then push an SDL user event so the toggle runs on the session loop like other input.
2. Low-level keyboard hook (`WH_KEYBOARD_LL`): sees every key system-wide. It's more invasive and
   conflicts with SDL's own keyboard-grab hook. Rejected.
3. Qt global shortcut libraries: no stock Qt API, and the stream runs in SDL's loop. Rejected.

## Design
- `app/streaming/input/capturetoggle.h` (pure, no SDL):
  - `decideCaptureToggle(captured, windowFocused)` returns `Release` only when focused and captured,
    otherwise `Grab`.
  - `ToggleDebounce`: ignores a second toggle within 300 ms. When SDL's own keyboard grab is active,
    both the in-window combo and the hotkey could see one press.
  - `ResumeClickGuard`: after a menu action, the next left-button release within 1000 ms does not
    resume capture.
- `SdlInputHandler::toggleCaptureFromShortcut()` is used by the in-window combo and by the hotkey
  event. On `Grab` from an unfocused window it calls `SDL_RaiseWindow` before `setCaptureActive(true)`.
  It keeps today's hold-Ctrl+Alt "released counts as captured" rule.
- Windows (`Q_OS_WIN32`): `setWindow()` registers the hotkey (`MOD_CONTROL|MOD_ALT|MOD_SHIFT|MOD_NOREPEAT`,
  'Z') when the ungrab combo is enabled, and unregisters it for the old window. The destructor
  unregisters it and clears the message hook. If registration fails (another app owns the combo),
  this is logged and the in-window combo still works.
- `SDL_CODE_GLOBAL_CAPTURE_TOGGLE` (108) is handled in `Session`'s event loop.
- `ShortcutMenu::execute()` arms the resume-click guard after running a client action.
  `handleMouseButtonEvent` checks the guard before click-to-resume.

## Tests
- `tests/capture_toggle_tests.cpp` (g++ -Werror, run in CI next to `mouse_capture_tests`) covers the
  decision table, the debounce window and the guard's one-shot and expiry behaviour.
- Manual, on the Windows work PC:
  - In Outlook, press the hotkey: the stream comes to the front with the mouse grabbed.
  - Press it again: released.
  - The menu item releases.
  - After the stream ends, the hotkey does nothing.
