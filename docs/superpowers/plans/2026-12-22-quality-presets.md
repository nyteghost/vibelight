# Quality Presets Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gaming, Balanced and Quality presets in the per-PC Streaming profile window, covering frame rate, bitrate, color detail and VRR timing.

**Architecture:** `HostProfile` gains two optional values where -1 means "same as global". Pure functions in the settings headers hold the preset values and JSON handling. `ComputerModel` hands the dialog a list of presets for the current size, and the dialog fills its fields and highlights whichever preset matches.

**Tech Stack:** C++17, Qt 6 Core, QML (Qt Quick Controls 2), existing test programs.

**Spec:** `docs/superpowers/specs/2026-12-22-quality-presets-design.md`

## Global Constraints

- Gaming: fastest display's refresh rate clamped to 60..120, standard color, VRR mode 2. Balanced: 60, standard, mode 1. Quality: 60, 4:4:4, mode 0.
- Bitrate comes from the existing default-bitrate functions (PyroWave's when that codec is forced), clamped to 500..150000 kbps.
- A locked bitrate (global or this PC) is never changed by a preset.
- Resolution, automatic bitrate, HDR, codec, sound and monitor never change.
- Profile format stays version 1. Profiles without the new values behave exactly as before.
- No preset name is stored. No host change. No new dependency.

## Review Focus

- Existing profile opened and saved untouched: the stored JSON gains nothing. (Task 1)
- New stored value of the wrong type or out of range: profile is invalid, never silently global. (Task 1)
- Global VRR tuning was customised by hand: "same as global" keeps it exactly. (Task 2)
- Network check or in-stream lock rewrites the bitrate: color and timing survive. (Task 1, shared conversion)
- Invalid text in the size fields while choosing a preset: no preset applied, a clear message, nothing saved. (Task 3)

### Task 1: Preset values and storage

**Files:** Modify `app/settings/hostprofile.h`, `app/settings/hostprofilestore.h`. Test `tests/host_profile_tests.cpp`.

**Produces:** `HostProfile::yuv444` (-1, 0, 1) and `HostProfile::vrrMode` (-1, 0, 1, 2), both default -1; `enum class QualityPreset { Gaming, Balanced, Quality }`; `constexpr HostProfile presetProfile(QualityPreset, HostProfile base, int refreshHz)`; `bool hostProfileFromJson(const QJsonObject&, HostProfile&)`; `QJsonObject hostProfileToJson(const HostProfile&)`.

- [ ] Write failing tests: preset values at 0, 60, 75, 120 and 144 Hz; size and adaptive flag kept; old JSON loads as -1/-1 and writes back without new keys; round trip of new values; `"yuv444":2`, `"vrrMode":"1"` and `"vrrMode":1.5` are invalid.
- [ ] Run the `host_profile_tests` command from `.github/workflows/build.yml`. Expect a compile failure.
- [ ] Implement. Re-run. Expect `All host-profile persistence tests passed`. Commit.

### Task 2: Apply to new streams and expose to the window

**Files:** Modify `app/settings/streamingpreferences.cpp` (`forHost`), `app/gui/computermodel.{h,cpp}`. Test `tests/vrr/tst_vrrpreferences.cpp`.

**Consumes:** Task 1. **Produces:** `profileForComputer` map gains `yuv444`, `vrrMode`, `bitrateLocked`; `Q_INVOKABLE QVariantList ComputerModel::qualityPresets(int width, int height, int refreshHz) const` returning maps with `fps`, `bitrateKbps`, `yuv444`, `vrrMode` in the order Gaming, Balanced, Quality.

- [ ] Write a failing test: a profile with 4:4:4 and mode 2 changes the session snapshot but not the global object; -1 keeps global color and hand-tuned VRR timing.
- [ ] Run `tests/vrr/preferences.pro`. Expect the new test to fail.
- [ ] Implement with `applyVrrPreset` on the snapshot. `saveProfileForComputer` uses `hostProfileFromJson`. Re-run. Expect all pass. Commit.

### Task 3: The window

**Files:** Modify `app/gui/HostProfileDialog.qml`, `app/gui/PcView.qml`, `docs/HOST_PROFILES.md`, `docs/VIBELIGHT_BETA_ROADMAP.md`, `tests/qml/stubs/ComputerModel/ComputerModel.qml`. Test `tests/qml/tst_hostprofile.qml`.

**Consumes:** `qualityPresets`, the new map keys.

- [ ] Write failing tests: choosing each preset fills the fields and enables the profile; matching values highlight the preset and a manual edit shows Custom; locked bitrate stays; the bitrate change text reads `85 → 20 Mbps`; Cancel saves nothing; an old profile saves -1/-1; bad size text applies nothing and reports it.
- [ ] Run `bash scripts/test-dashboard.sh qmake6`. Expect the new tests to fail.
- [ ] Implement, re-run, expect all pass. Commit.

### Task 4: Verification

- [ ] Full local suite, code review, hosted builds on all platforms, artifacts verified.
