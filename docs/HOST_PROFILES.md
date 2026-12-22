# Per-host streaming profiles (beta)

Open a computer's context menu in Vibelight and choose **Streaming profile…**.
The host card previews the active quality override. Enable the custom profile,
review resolution, FPS, bitrate ceiling and live adaptive bitrate, then Save.
Cancel discards the draft. Disable the checkbox and Save to return that host to
global defaults.

## Presets

**Gaming**, **Balanced** and **Quality** fill in the profile. Nothing is saved
until Save, and every value can still be changed by hand.

| Preset | Frame rate | Color detail | VRR timing |
|---|---|---|---|
| Gaming | fastest display, 60 to 120 | Standard | Low Latency |
| Balanced | 60 | Standard | Balanced |
| Quality | 60 | Full (4:4:4) | Smooth |

The bitrate is VibeLight's usual default for that mode, at most 150 Mbps, and the
editor shows the change. A locked bitrate is left alone. Resolution, HDR, codec,
audio, monitor and adaptive bitrate never change. These are starting points, not
measured optima.

The preset name is not stored. The editor names a preset only while the values
match it, so Gaming saved with a 120 Hz display attached shows as Custom when only
a 60 Hz display is connected.

Color detail and VRR timing can be set to **Same as global settings**, which is
what profiles saved by older versions use. Older betas can read a profile with the
new values, but drop them if they save it.

## Storage

This first version stores one quality profile per discovered host identity on
this client. Renaming a computer or changing its address does not change the
profile key. It does not sync settings between clients or write configuration to
the host. Values are stored as a versioned entry beside the client's existing
settings; global values and the existing per-host monitor choice are preserved.

The editor shows the monitor currently saved for that PC. Use **Choose Monitor**
in the PC menu to change it. Profile reset does not erase that selection. The
existing secondary-window monitor isolation and host capability checks remain.

## Applying settings

- New GUI streams use an independent preference snapshot with that host's
  overrides. Other hosts continue using their own profiles or global defaults.
- Existing streams and their reconnect attempts retain the interrupted session's
  quality snapshot. Saving a profile does not modify a live session.
- Explicit command-line preferences take precedence: the CLI quality path does
  not load the saved GUI host profile. Existing CLI monitor behavior is retained.
- Codec, HDR, decoder, audio, window and input preferences inherit global
  settings when a new GUI stream is created. So do color detail and VRR timing
  unless the profile sets them. Existing capability negotiation, decoder warnings and compatibility fallbacks still apply.
- Live adaptive bitrate uses the profile's explicit toggle, requires a compatible
  host, and retains the existing secondary-window and NVIDIA-host exclusions.
  This differs from automatic default-bitrate calculation when global resolution
  changes. A custom profile bitrate is an explicit ceiling.

Profile ranges match the existing custom display controls: 256–8192 pixels per
axis, 10–9999 FPS, and 500–150000 kbps. Supported stream modes still depend on
host/client hardware. Custom profiles currently cap bitrate at 150 Mbps; an
unprofiled host retains the existing global unlocked-bitrate option.

Malformed or future-version profile entries are ignored, with global defaults
used instead. The editor warns before an explicit replacement. Invalid values
are rejected; storage failure leaves the dialog open with an error. Reads never
delete an invalid entry automatically.

## Validation

Qt-free tests cover numeric limits. A Qt Core test uses temporary INI files to
verify identity isolation, persistence, invalid/future data handling, reset,
monitor/global preservation and write failure. No test writes real client or
host settings. Qt Quick tests exercise Save/Cancel, typed values, bad input,
storage failure and a short/narrow dialog window.

Before promoting this feature, manually test two hosts with different profiles,
restart the client, rename a host, Cancel an edited draft, disable/reset one
profile, type a value and click Save without pressing Enter, and enter invalid
editor text. Confirm global settings and the other host remain unchanged.

During a controlled session, edit that host's stored profile, interrupt the
client network briefly and reconnect: the old stream should keep its quality.
A new stream should use the saved profile. Verify explicit CLI flags, adaptive
bitrate on/off, unsupported modes, secondary windows, keyboard/controller focus,
and the editor at short/narrow window sizes. Build/test success is not equivalent
to real streaming or hardware validation.

## Host-selection two-factor verification (beta)

For a paired Vibebeam host advertising `2fa-preflight`, selecting the
computer tile (or **View All Apps**) checks the host's 2FA status before the
application grid opens. Codes are sent in a bounded, pinned-HTTPS POST body
and are never written to settings. Cancel, wrong code, lockout, unpaired
client and network failures all block navigation; an incorrect code can be
retried without leaving Computers.

Older hosts retain the original launch-time code prompt. The host continues
to enforce 2FA at every stream launch/resume, including after its existing
120-second per-client grace expires. Thus staying in the app list for more
than two minutes may cause another prompt; the client never fakes a lasting
trusted session. The early prompt does not replace or weaken the host gate.

After matching beta host/client builds pass CI, manually test correct code,
wrong code, cancel, host disconnect while waiting, exempt clients, backup
code consumption, and a stream started after grace expiration.
