# Vibelight beta — UI modernization and remote desktop roadmap

Status: **in progress** (October 30, 2026). Keep the existing Qt/QML
streaming engine, input handling, host pairing, and command-line flows intact.
All UI work first targets `beta/next-features-20261028`.

## Existing / staged (test status matters)

- Previously user-tested: automatic bitrate adjustment, monitor selection,
  screenshots and bidirectional file transfer.
- Existing: 30-minute idle confirmation and graceful disconnect flow.
- Existing: reconnect sessions via `StreamSegue.qml`.
- Staged: host dashboard cards with online/offline status and visible Display
  action, plus progressively backed-off bounded reconnect attempts.
- **The new UI and reconnect changes require a successful Windows x64 build
  and hands-on keyboard/gamepad, capture, and reconnect testing.**

## Phase 1 — UI without engine rewrite

- [ ] Finish modern host dashboard and readable connection states.
- [ ] Verify all host card actions work via mouse, keyboard, and controller.
- [ ] Preserve focus/scrolling on narrow, ordinary, and ultrawide screens.
- [ ] Add display manager with per-host physical/virtual monitor, resolution,
      refresh-rate selection and last-known selection.
- [ ] Introduce in-session controls for quality, screenshots, files, monitors,
      and disconnect, without interrupting the streaming path.
- [x] Reorganize settings into a responsive categorized workspace with global
      search, dedicated transfer/diagnostic/update sections and advanced controls.
      Automated UI checks pass; real-device/controller smoke testing remains.

## Phase 2 — resilience and picture quality

- [ ] Test bounded reconnect with temporary host/network outage, explicit
      cancellation, stale session cleanup, and intentional disconnect.
- [x] Gaming, Balanced and Quality presets with advanced overrides, per PC.
      Automated checks only; real streams on Windows are untested.
- [ ] Adaptive FPS/bitrate tuning using real latency and packet-loss telemetry.
- [ ] Clear session status with latency, codec, FPS, bitrate and warnings.
- [ ] Compatible host-version checks and explanatory failure messages.

## Phase 3 — transfers and updates

- [ ] Drag/drop transfers, progress and errors, destination folder, history.
- [ ] Cancel/resume transfer with checksum/integrity verification and safeguards.
- [ ] One-click redacted diagnostics export; no automatic upload.
- [ ] Main/Beta update channels, source verification, release notes, rollback.
- [ ] Windows installer/package build and e2e smoke tests before main promotion.

## Gate

No client beta build should be recommended until the exact Windows x64 run is
successful and its downloadable artifact is verified. A successful Windows
client beta is **not** approval to install an unvalidated Vibebeam host on
production CachyOS.

## Vibe Intelligence — quality recommendations with safe apply/undo (planned)

- [ ] Collect local per-session quality signals (FPS, frame pacing, bitrate,
      RTT/jitter, packet loss, encoder/capture latency and drops where available),
      with explicit missing-data states and no telemetry upload by default.
- [ ] Recommend a specific, supported quality adjustment only when a sustained
      trend and minimum sample window justify it; show the observed evidence,
      predicted trade-off, and confidence/uncertainty. Avoid repeated prompts
      with hysteresis and cooldowns.
- [ ] Present **Apply**, **Not now**, and **Don't suggest again for this host**;
      never silently change resolution, refresh rate, codec, or virtual displays.
- [ ] On Apply, snapshot all affected client and host settings, verify capability
      and compatibility, change only the scoped parameters, and confirm the
      stream remains healthy within a bounded observation window.
- [ ] Provide a prominent **Undo** that restores the exact prior settings;
      auto-rollback on failure, disconnect, timeout, or degraded stream, with
      explicit feedback if any setting cannot be restored.
- [ ] Persist only user-approved per-host preferences, make suggestions
      opt-out, and avoid GPU-intensive inference during active streaming.
- [ ] Test unsupported settings, stale telemetry, rapid reconnects, competing
      manual edits, failed apply, partial rollback, and host/client version
      mismatch before enabling in beta.

Status: **roadmap only; not implemented**. Initial recommendations should use
transparent local rules/statistics; optional AI explanation can follow later.

## Vibe Intelligence — operating modes (planned)

- [ ] **Off:** Disable Vibe Intelligence recommendations and AI explanations;
      core streaming, manual quality controls, and essential safety protections
      continue working normally.
- [ ] **Smart Local (default):** Free, offline-first rules and lightweight
      statistical analysis for quality/connection recommendations. No model,
      account, subscription, API key, cloud service, or GPU inference required.
      All proposed setting changes require explicit Apply, support Undo, and
      automatically roll back on failed or degraded results.
- [ ] **Local AI (opt-in):** Add optional plain-language diagnostic explanations
      using a user-installed local model. Never require or automatically download
      a model. Allow inference to pause during active gaming/streaming; use
      sanitized summaries rather than raw secrets, tokens, or file contents.
- [ ] Keep all modes optional, selectable in settings, and usable without
      internet access. No telemetry or diagnostics leave the device by default.
      No cloud AI dependency in the core product; any future cloud integration
      must be a separately consented optional feature.
- [ ] Persist the chosen mode locally, clearly indicate model availability,
      and degrade gracefully from Local AI to Smart Local when a model is absent
      or resource limits are reached (without silently enabling cloud access).
- [ ] Test offline operation, mode switching, opt-out, no-model behavior,
      resource usage during streams, privacy boundaries, and Apply/Undo safety.

**Implementation status:** roadmap only; these modes are not yet shipped.

## October 31 continuation: reconnect controls

- Added a visible, focused **Cancel reconnect** action and Escape shortcut during
  retry delays. Cancellation discards the unstarted retry and returns to the host
  UI without a host quit request. Once initialization begins, existing streaming
  disconnect controls retain ownership of teardown.
- Stop pending retry timers when leaving the page. Keep the five-attempt limit
  and progressively bounded delay.
- Wrap connection status within the available width on narrow windows.
- Local Qt-free logic tests pass; the exact Windows build and hands-on QML tests
  are still required. Do not interpret logic-test success as QML runtime coverage.

Required manual cases: cancel the first and last delayed retry via mouse and
Escape, leave the page during a wait, restore network before/after cancellation,
retry manually afterward, exhaust all retries, and explicitly disconnect a
healthy stream without triggering recovery. Check keyboard/gamepad focus at
narrow and normal widths. Original source baseline `5d3baf80faf3` passed
[Windows build](https://github.com/nyteghost/vibelight/actions/runs/41205790559);
new commits require their own result before recommending a download.

Host installation, UI and tray testing: see the companion repository's
[CachyOS beta guide](https://github.com/nyteghost/vibebeam/blob/beta/host-download-20261028/docs/BETA_CACHYOS_TESTING.md).

## Next priorities and candidate additions

The reconnect controls at `2297e96b6ae1` passed
[Windows build](https://github.com/nyteghost/vibelight/actions/runs/41222258530).
Keyboard/controller and real-stream teardown testing remain required.

1. Connection doctor: explain host/client compatibility, network and decoder
   failures from observed evidence; keep unknown metrics visibly unknown.
2. Per-host profiles: remember quality, notification position and monitor choices;
   preview settings and preserve advanced/manual overrides.
3. Session review: show FPS/bitrate trends, reconnect events and cleanup outcomes,
   with an explicitly copied redacted support summary and no automatic upload.
4. Monitor preview: distinguish physical and virtual outputs, retain last-known
   choices, and verify ownership before any virtual-display cleanup.
5. Update center: distinguish installed and running versions from beta artifacts;
   verify provenance and rollback availability before offering a planned update.

These extend the existing phases. The host's read-only FPS guidance does not
supply client RTT, delivered FPS or packet loss. A client telemetry contract,
capability validation and tested setting transactions must precede Apply/Undo.

## Connection Doctor companion checkpoint

The Vibebeam beta now has a host-only Connection Doctor at `/v2/doctor`, with
read-only fresh host snapshots and a previewable support summary. It distinguishes
configured capture from observed capture and does not claim client compatibility,
RTT, loss, delivered FPS, NVENC backend selection or display cleanup verification.
The client-side doctor/telemetry contract remains future work.

Next everyday-use priorities remain per-host profiles and quality presets. Quick
Connect favorites, a focused in-session toolbar and a transfer center with
checksum-verified resume complement the existing UI and reliability phases.
Preserve the current pairing, streaming/input paths and manual overrides.

## Per-host profiles: implemented on beta

- Versioned client-local quality profiles keyed by discovered host identity;
  resolution, FPS, bitrate ceiling and live adaptive bitrate toggle.
- Host card summary and a keyboard-accessible profile editor with explicit Save,
  Cancel and return-to-global behavior. Existing per-host monitor choice is shown
  and preserved; codec/HDR/audio/input and other advanced settings inherit defaults.
- Session-owned preference snapshots isolate hosts and global defaults. Explicit
  CLI preferences bypass GUI profiles; reconnects clone the interrupted session's
  snapshot rather than reading a newly edited profile.
- Reject invalid values, preserve malformed/future entries until explicit action,
  and surface storage errors. Add Qt Core persistence/isolation tests to CI.
- See [profile behavior and smoke tests](HOST_PROFILES.md). Named presets/multiple
  profiles per host, profile sync and live Apply/Undo remain future work.

## Visual remodel: settings workspace and dashboard actions

- Replace the two long settings columns with a fixed search/header and category
  navigation: Connections, Displays, Streaming & audio, Input & controllers,
  Interface, Transfers & clipboard, Diagnostics, Updates and Advanced.
- Use a sidebar on wide windows and a section picker on compact windows. Keep a
  single readable content column, keyboard focus scrolling and explicit empty
  search results. Search spans every category; clearing returns to the selected
  section. Choosing another section clears the query.
- Split mixed cards so adaptive bitrate belongs to Streaming, received-file and
  clipboard controls belong to Transfers, and update actions are separated from
  diagnostics. Controls remain instantiated while hidden, preserving drafts and
  signal connections. Existing preference write expressions are preserved.
- Add a direct Profile action and P shortcut to each host card alongside Display/D;
  retain the controller context menu and existing host launch behavior.
- Qt Quick tests cover category/search navigation, compact layout, focus, and
  preserving control state without preference writes when filtering.

This is a settings/navigation and dashboard UI increment. The full monitor
manager, in-session toolbar, transfer center, presets and final visual polish
remain open work; real keyboard/controller and streaming smoke tests still apply.

Validation for the settings increment: 13 Qt Quick checks pass locally (including
profile-editor lifecycle checks), plus a full-page render using stubbed host/system
interfaces at desktop and narrow sizes. The full-page preview preserves every
preference property across category changes and search. Original settings/control
IDs and preference-write expressions were checked before and after regrouping.
Live streaming, actual display hardware and controller checks remain manual gates.

## Vibelight TV — dedicated Shield client

A separate Android-native integration now lives in `android-tv/` on this beta
branch. See the [TV roadmap](../android-tv/docs/ROADMAP.md),
[architecture](../android-tv/docs/ARCHITECTURE.md) and
[Shield installation/testing guide](../android-tv/docs/SHIELD_GUIDE.md).
Desktop streaming and QML remain independent. The TV integration reuses pinned
Moonlight Android pairing/transport/MediaCodec/audio/input paths and adds a
Vibelight TV dashboard and explicit next-stream profiles/guidance.

The Android workflow must pass on the exact head before its APK is recommended.
Hardware streaming, HDR, controllers, latency and cleanup remain physical-device
gates. This does not finish the desktop display manager, toolbar or transfer center.

## November 2 — app launch and context-menu reliability

- Fixed the stream page's QtQuick import: its reconnect `Shortcut` was unavailable
  under import 2.0, preventing the page from loading after an app tile click.
- App/quit page creation now checks component readiness and object creation, and
  presents a visible error instead of silently pushing a null page.
- Direct Launch and Hide Game explanations are inline, wrapped menu text instead
  of hover tooltips obscured by the context menu. Menus are bounded to the view,
  preserve checkbox space, inherit theme text colors and expose accessible help.
- Added Qt Quick tests using isolated app/session/navigation stubs: real tile
  mouse activation reaches session initialization/start, a missing component
  yields an error without starting a session, and narrow menu descriptions and
  keyboard checkbox activation remain usable.
- The test failed before the import fix and passes with Qt 6.12 after it. Existing
  profile/settings UI tests and Qt-free logic tests also pass locally. Hosted
  Windows packaging and physical host streaming remain separate validation gates.

## Passive streaming check (November 2 beta)

- [x] Ten-second observation, cancellation, explicit remote/LAN context and redacted ZIP/prompt export in the desktop shortcut menu.
- [x] Measured frame/decode/RTT/receive-rate fields; unknown metrics remain unavailable. No automatic setting changes.
- [x] Companion authenticated, read-only Vibebeam capture observations with older-host fallback.
- [ ] Exact Windows and Arch build artifacts verified for these changes.
- [ ] Physical work-to-home test and cursor/audio/display cleanup confirmation.
- [ ] Per-session host encoder/applied-bitrate telemetry, optional cleanup recording and Android TV diagnostic UI.

See [Streaming check](STREAMING_CHECK.md). Existing host-card 2FA work remains a separate paused draft.

### Bitrate lock — November 14, 2026

- Added a persistent Settings lock with precedence over global and host-profile
  automatic adaptation, preserving manual target selection and host limits.
- Prevented automatic resolution/FPS/color target resets and the launch-time
  YUV444 fallback target reset while locked.
- Added compile-time policy regressions for all lock/adaptation combinations.
- Windows CI and physical streaming validation pending; live in-stream toggling
  is not part of this increment.

### Network bitrate advisor — November 14, 2026

Implemented a 20-second passive network check, conservative keep/lower target
advice, explicit per-host Apply-and-lock and unlock actions, and counter/quality
regressions. Full active client-to-host bandwidth testing needs new authenticated
host support and remains open. Local policy tests pass; Windows CI and physical
remote/LAN validation remain pending. No performance improvement is claimed.


### Persistent mouse unlock — November 22, 2026

- Added an opt-in saved **Keep mouse unlocked between screens** option in
  Settings and the root streaming menu. It overrides relative mouse capture and
  pointer-region confinement, including after resume clicks and menu dismissal.
- Normal mouse-mode preferences are retained; explicit game-mode switching exits
  the override. The host protocol, host installation and releases are unchanged.
- Policy and temporary-file settings tests added to CI. Physical Windows
  dual-screen, scaling, focus, drag and stock-host checks remain pending.
- See [Mouse unlock](MOUSE_UNLOCK.md) for controls, limits and the test checklist.

### Task 1 — explicit bitrate ownership (unvalidated on hardware)

Source audit found one live desktop controller: per-host adaptation configures
that controller and the host advisor is read-only. The proposed session arbiter
centralizes ownership, pending/confirmed state, failure handling and the existing
cooldown timeline. It preserves the single-controller algorithm and next-stream
Apply-and-lock behavior. [Inventory, design and tests](BITRATE_OWNERSHIP.md).
CI results belong to the exact PR head; physical Windows/CachyOS validation and
any future feature-negotiated distributed ownership remain open. No promotion.
