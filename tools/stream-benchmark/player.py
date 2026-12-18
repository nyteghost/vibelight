#!/usr/bin/env python3
"""Local, user-started workload for the VibeLight three-phase check."""
import json
import math
import os
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path


def phase_at(ms):
    return min(3, ms // 20000)


def summary(times):
    gaps = sorted(b - a for a, b in zip(times, times[1:]))
    return {
        "events": len(times),
        "events_per_second": len(times) / 10,
        "p95_gap_ms": round(gaps[math.ceil(.95 * len(gaps)) - 1], 2) if gaps else None,
        "max_gap_ms": round(max(gaps), 2) if gaps else None,
        "cadence_ok": len(times) >= 570 and bool(gaps) and max(gaps) <= 100,
    }


def prepare_clip(path):
    # No network sources, audio, installation or access to personal videos.
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "testsrc2=size=1920x1080:rate=60:duration=22", "-an", "-c:v",
                    "libx264", "-threads", "3", "-preset", "ultrafast", "-crf", "20",
                    "-pix_fmt", "yuv420p", str(path)], check=True, timeout=180)


def main(ready=None):
    from PySide6.QtCore import QObject, QTimer, QUrl, QStandardPaths, Slot, Qt
    from PySide6.QtGui import QGuiApplication
    from PySide6.QtQml import QQmlApplicationEngine
    from PySide6 import QtMultimedia, QtQuick, QtQuick3D  # Register Qt types.

    os.umask(0o077)
    app = QGuiApplication(sys.argv)
    app.setQuitOnLastWindowClosed(False)
    destination = QStandardPaths.writableLocation(QStandardPaths.DownloadLocation)
    if not destination:
        raise RuntimeError("No Downloads directory available")
    folder = Path(destination) / "VibeLight" / "Benchmarks"
    folder.mkdir(parents=True, exist_ok=True)
    print("Preparing a silent local clip. Wait for the ready screen.", flush=True)
    with tempfile.TemporaryDirectory(prefix="vibelight-benchmark-") as tmp:
        clip = Path(tmp) / "motion.mp4"
        prepare_clip(clip)
        engine = QQmlApplicationEngine()
        engine.setInitialProperties({"clip": QUrl.fromLocalFile(str(clip))})
        engine.load(QUrl.fromLocalFile(str(Path(__file__).with_name("Player.qml").resolve())))
        if not engine.rootObjects():
            raise RuntimeError("Player failed to load")
        window = engine.rootObjects()[0]
        timer = QTimer()
        timer.setTimerType(Qt.TimerType.PreciseTimer)
        timer.setInterval(8)

        class Recorder(QObject):
            start = None
            done = False
            phase = -1

            def __init__(self):
                super().__init__()
                self.swaps = [[], [], []]
                self.video = []
                self.starts = []
                self.utc = None
                self.positions = []

            def elapsed(self):
                return (time.monotonic_ns() - self.start) / 1e6

            @Slot()
            def begin(self):
                if self.start is not None or self.done or not window.isActive():
                    return
                self.utc = datetime.now(timezone.utc)
                self.start = time.monotonic_ns()
                self.advance()
                timer.start()

            @Slot()
            def advance(self):
                ms = self.elapsed()
                phase = int(phase_at(ms))
                if phase == 3:
                    self.finish("complete")
                    return
                if phase != self.phase:
                    if phase != self.phase + 1 or ms - phase * 20000 > 1000:
                        self.finish("timing_interrupted")
                        return
                    self.phase = phase
                    self.starts.append(round(ms, 2))
                    window.setProperty("phase", phase)
                if phase == 2:
                    window.setProperty("flightSeconds", (ms - 40000) / 1000)

            @Slot()
            def swapped(self):
                if self.phase >= 0 and not self.done:
                    t = self.elapsed() - self.phase * 20000
                    if 5000 <= t < 15000:
                        self.swaps[self.phase].append(t)

            @Slot(float)
            def video_frame(self, position):
                if self.phase == 1 and not self.done:
                    t = self.elapsed() - 20000
                    if 5000 <= t < 15000:
                        self.video.append(t)
                        self.positions.append(position)

            @Slot()
            def focus(self):
                if self.phase >= 0 and not window.isActive():
                    self.finish("focus_lost")

            @Slot(str)
            def finish(self, reason):
                if self.done:
                    return
                self.done = True
                timer.stop()
                window.hide()
                app.quit()
                if self.utc is None:
                    print("Stopped before start:", reason, flush=True)
                    return
                video = summary(self.video)
                progress = self.positions[-1] - self.positions[0] if self.positions else 0
                video["progress_ms"] = progress
                flight = summary(self.swaps[2])
                valid = (reason == "complete" and video["cadence_ok"] and
                         9400 <= progress <= 10600 and flight["cadence_ok"])
                report = {"schema": 1, "started_utc": self.utc.isoformat(timespec="milliseconds"),
                          "phase_starts_ms": self.starts, "outcome": reason,
                          "motion_source_check": "ready_for_comparison" if valid else "inconclusive",
                          "idle_desktop": "underlying desktop activity unverified",
                          "video_sink": video, "flight_window_swaps": flight,
                          "limits": "Middle ten seconds only. Video callbacks and window swaps do not prove scanout or stream delivery."}
                with tempfile.NamedTemporaryFile(mode="w", dir=folder, delete=False,
                        prefix=self.utc.strftime("Player-%Y%m%d-%H%M%S-"), suffix=".json") as f:
                    json.dump(report, f, indent=2)
                print("Player report:", f.name, flush=True)

        recorder = Recorder()
        window.begin.connect(recorder.begin)
        window.stopRun.connect(recorder.finish)
        window.videoFrame.connect(recorder.video_frame)
        window.activeChanged.connect(recorder.focus)
        window.frameSwapped.connect(recorder.swapped, Qt.ConnectionType.QueuedConnection)
        timer.timeout.connect(recorder.advance)
        QTimer.singleShot(180000, lambda: recorder.finish("timeout"))
        window.showFullScreen()
        window.requestActivate()
        print("Ready. Arm the beta client and press Space once.", flush=True)
        if ready is not None:
            QTimer.singleShot(750, lambda: ready(window))
        result = app.exec()
        window.setProperty("phase", -2)
        return result


if __name__ == "__main__":
    sys.exit(main())
