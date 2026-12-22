"""Pairing rules for the client ZIP and the host player record."""
import json
import tempfile
import zipfile
from pathlib import Path

import compare


def window(phase, fps=60.0):
    return {"phase": phase, "collection_status": "passed", "client_commit": "abcdef1",
            "measured": {"incoming_frame_rate_including_missing_frames": fps},
            "host": {"status": "available", "host_version": "2.0.2", "host_commit": "9be8bb6be"}}


def client(**extra):
    names = ["idle_desktop", "local_video_1080p60", "synthetic_3d"]
    return {"kind": "three_phase_check", "schema": 1, "started_utc": "2026-12-18T20:45:20.000Z",
            "client_version": "6.8.1", "client_commit": "abcdef1",
            "phases": [window(n) for n in names], **extra}


def player(**extra):
    return {"schema": 1, "started_utc": "2026-12-18T20:45:18.632+00:00", "outcome": "complete",
            "motion_source_check": "ready_for_comparison", **extra}


good = compare.pair(client(), player())
assert good["verdict"] == "comparable" and not good["problems"]
assert good["start_difference_s"] == 1.368
assert good["host"] == "2.0.2 (9be8bb6be)" and good["client"] == "6.8.1 (abcdef1)"
# A metric nobody measured stays unknown rather than zero.
assert good["phases"][0]["mean_decode_ms"] is None

for c, p, words in (
        (client(stopped_reason="lost_focus"), player(), "lost_focus"),
        (client(phases=[]), player(), "0 of 3"),
        (client(started_utc="2026-12-18T21:45:20.000Z"), player(), "different runs"),
        (client(started_utc="garbage"), player(), "start time"),
        (client(), player(outcome="focus_lost"), "focus_lost"),
        (client(), player(motion_source_check="inconclusive"), "motion source"),
        (client(), None, "No player record")):
    result = compare.pair(c, p)
    assert result["verdict"] == "inconclusive"
    assert any(words in x for x in result["problems"]), (words, result["problems"])

# An idle desktop may legitimately supply few frames. That alone is not a problem.
quiet = client()
quiet["phases"][0]["collection_status"] = "inconclusive"
assert compare.pair(quiet, player())["verdict"] == "comparable"
quiet["phases"][1]["collection_status"] = "inconclusive"
assert compare.pair(quiet, player())["verdict"] == "inconclusive"

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    with zipfile.ZipFile(tmp / "Three-phase-x.zip", "w") as z:
        z.writestr("report.json", json.dumps(client()))
    (tmp / "Player-old.json").write_text(json.dumps(player(started_utc="2026-12-17T20:45:18.632+00:00")))
    (tmp / "Player-new.json").write_text(json.dumps(player()))
    (tmp / "Player-broken.json").write_text("{")
    report = compare.read_client(tmp / "Three-phase-x.zip")
    assert compare.nearest_player(report, tmp).name == "Player-new.json"
    assert compare.main([str(tmp / "Three-phase-x.zip"), str(tmp)]) == 0
    assert compare.main([str(tmp / "Three-phase-x.zip"), str(tmp / "missing")]) == 1
