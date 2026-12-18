# VibeLight Desktop benchmark

Use the matching beta desktop client and an existing paired 1920×1080, 60 fps Desktop stream. On the host use Python 3 with PySide6 (Quick, Quick3D and Multimedia) and FFmpeg with libx264. This utility needs no administrator privileges or service changes.

1. Close other motion and notifications, then run `python3 player.py` inside the streamed desktop. Minimize the terminal before the ready screen opens if possible. A silent 22-second 1080p60 test-pattern video is generated locally. No downloads.
2. Once the ready screen appears, press Ctrl+Alt+Shift+H in VibeLight. Choose Tools & session → Arm 3-phase benchmark. Keep the player focused. Press Space once within 60 seconds. Both sides observe this ordinary keystroke. Leave the stream untouched.
3. The player stays focused and becomes transparent for the idle desktop. After 20 seconds the local clip plays. After 40 seconds a scripted 3D flight starts. At 60 seconds the player closes. Escape cancels. Loss of focus can invalidate the run. If either side stops, cancel the other and restart both.
4. Compare the client Downloads/Vibelight/Diagnostics/Three-phase-*.zip with the host Downloads/VibeLight/Benchmarks/Player-*.json. Check timestamps and phase order before interpreting the middle ten seconds of each phase. The machines do not share a clock or automatic start acknowledgement. If the player did not start, a window lost focus, or the motion source was slow, mark the run inconclusive. Video-sink callbacks and Qt window swaps do not establish physical presentation. A static desktop can legitimately yield few new frames. This tests synthetic motion, not YouTube delivery or a particular game.

Only phase timings and counters are written by the player. No files are uploaded automatically. The clip is temporary. The player waits up to three minutes total including the run. The checks do not change bitrate, capture, display modes or host services.
