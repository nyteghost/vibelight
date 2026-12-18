"""Full hosted smoke test. Send a Space event only to our isolated Qt window."""
import os
import json
from pathlib import Path

from PySide6.QtCore import Qt
from PySide6.QtTest import QTest
import player

assert os.environ.get("GITHUB_ACTIONS") == "true"
assert os.environ["HOME"] == os.environ["RUNNER_TEMP"] + "/benchmark-test"
assert player.main(lambda w: QTest.keyClick(w, Qt.Key.Key_Space)) == 0
paths = list(Path.home().rglob("Player-*.json"))
assert len(paths) == 1
report = json.loads(paths[0].read_text())
print(report)
assert report["outcome"] == "complete"
assert len(report["phase_starts_ms"]) == 3
# Software rendering on the runner cannot establish hardware cadence.
assert report["video_sink"]["events"] > 10 and report["video_sink"]["progress_ms"] > 1000
assert report["flight_window_swaps"]["events"] > 10
