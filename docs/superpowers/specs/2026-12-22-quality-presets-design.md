# Quality presets: short design

Status: approved by the owner on 2026-12-22. Base: `integration/20261217` at dc493ba5.

## Intent

Pick Gaming, Balanced or Quality for a PC and get a stream that suits the job, without understanding every setting. The detailed settings stay available. (The reason is Claude's reading; the owner has not corrected it.)

## Approaches

- **A. Picture and timing (owner's choice, 2026-12-22):** a preset sets resolution-independent profile values plus color detail and VRR timing. The presets really differ and nothing leaks to other PCs. Cost: two more stored settings.
- **B. Speed and bitrate only:** smallest change, but Gaming and Quality would differ by little more than numbers.

## Behaviour

| Preset | Frame rate | Color detail | VRR timing | Bitrate |
|---|---|---|---|---|
| Gaming | fastest display's refresh rate, at most 120, at least 60 | standard | lowest delay | `getDefaultBitrate` for that mode |
| Balanced | 60 | standard | balanced | same |
| Quality | 60 | full, 4:4:4 | smoothest | same function, which doubles it for 4:4:4 |

- Buttons in the existing Streaming profile window: Gaming, Balanced, Quality, Custom. Choosing one fills in the fields and turns the custom profile on. Save and Cancel work as today.
- Show the bitrate change before saving, for example `85 → 20 Mbps`.
- Bitrate locked (globally or for this PC): the preset leaves the bitrate alone and the window says so.
- Results above 150 Mbps are capped at the profile maximum.
- Resolution, automatic bitrate, HDR, codec, sound and monitor never change.
- Two new fields, Color detail and VRR timing. Each offers "Same as global settings". Existing profiles have that value, so they behave exactly as before.
- Only new streams change. Reconnects keep the running session's settings, as today. Command-line launches ignore profiles, as today.
- Full color needs support on both PCs. If it is missing, today's launch warning and fallback apply. The window says that full color can be slower on a client GPU without 4:4:4 decoding.

## Calls made by Claude

- **No preset name is stored.** The window highlights whichever preset matches the current values. A stored name could go stale, because the in-stream bitrate lock and the network check also write the profile. Consequence: Gaming saved on a 120 Hz screen shows as Custom while only a 60 Hz screen is connected. The saved values do not change.
- The two new values are optional entries in the version 1 profile. Older betas still read the profile. If one saves it again, those two entries are lost and fall back to global.
- An out-of-range new value makes the profile invalid, like the existing fields.
- With VRR on, the client already runs just below the display's refresh rate (`resolvePresetFps`). Presets do not touch that.

## Where

`hostprofile.h` (two fields, preset function), `hostprofilestore.h` (read and write), `StreamingPreferences::forHost` (apply; use `applyVrrPreset` on the snapshot so mode and timing values match), `ComputerModel::profileForComputer` and `saveProfileForComputer`, `HostProfileDialog.qml`, `docs/HOST_PROFILES.md`. No host change.

## Tests, written first

- Preset values for 60, 120, 144 and unknown refresh rates, the 150 Mbps cap, and the bitrate lock.
- Storage: old profile loads unchanged, new values survive a round trip, invalid values are rejected, other PCs and global settings are untouched.
- A session snapshot gets the profile's color and VRR timing. "Same as global" keeps the global ones, custom VRR tuning included. The in-stream bitrate lock keeps both new values.
- Window: choosing a preset fills the fields, a manual edit shows Custom, Cancel saves nothing, keyboard and controller navigation.
- Hosted Windows, macOS and Linux builds.

## Not included

Named or multiple profiles per PC, per-game presets, changing a live stream, automatic tuning, a global default preset.

## Limits

The values are starting points, not measurements. How they look and feel needs a real stream, and Windows testing waits for a Windows computer.
