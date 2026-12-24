# TV home and local streaming: design

Approved by the owner on 2026-12-24. TV first, then the desktop home screen.

## Intent

Open either app, press Play once, and be back in the last game. Streaming on the home network should start faster and recover by itself.

## TV app

- **Home:** the last game (or the one running now) with artwork, Play, Quality and, when it is running, Quit. Then recent games, then PCs.
- **Play** wakes the PC when a MAC address is known, waits up to two minutes, checks the game still exists, and starts it. It never quits another game.
- **Presets** match the desktop names: Gaming, Balanced, Quality. They set frame rate, bitrate and frame pacing for the next stream. Resolution, HDR and codec never change. This replaces the earlier bitrate-only rule, with the owner's approval.

| Preset | Frame rate | Bitrate, share of the default for the mode | Pacing |
|---|---|---|---|
| Gaming | highest the display and decoder support, 60 to 120 | 75% | lowest latency |
| Balanced | 60 | 100% | balanced |
| Quality | 60 | 125%, at most 150 Mbps | smoothest |

- **Reconnect:** after an unexpected drop, up to five tries with a countdown and Cancel. It first asks the PC whether the same game is still running, so a closed game is never started again on its own.
- **While playing:** a one-line readout (off by default) and a short menu. Quality and Stream health are one level down.
- **Tune for this TV:** measures the paired PC's existing speed test, the decoder and the display, then suggests resolution and preset. Apply and Undo are explicit.
- **Game mode:** asks the TV for low-delay processing (Android 11+). It is a request. The app reports whether the display says it supports it.
- **LAN failures** skip Moonlight's internet port test, which only adds delay there.

## Desktop app

Continue and recent games first, compact PC cards below, larger artwork, clearer focus, darker dialog backdrop.

## Approaches

1. Extend the existing Java views and their pure logic classes. Chosen: tested, no new dependencies.
2. Rewrite in Compose. Rejected: larger app, and no Shield measurements to justify it.
3. Only restyle. Rejected: does not cut the steps to a game.

## Not changing

Pairing, protocol, host, master, codec and HDR choices. No accounts, no uploads.

## Not provable here

Shield decoding, delay, game mode and controllers need the owner's TV.
