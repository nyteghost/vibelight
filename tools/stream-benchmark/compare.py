#!/usr/bin/env python3
"""Pair a client Three-phase ZIP with the matching host player record."""
import json
import sys
import zipfile
from datetime import datetime
from pathlib import Path

LIMIT = 1024 * 1024
PHASES = ("idle_desktop", "local_video_1080p60", "synthetic_3d")
METRICS = ("incoming_frame_rate_including_missing_frames", "mean_decode_ms",
           "network_dropped_frame_percent", "pacer_dropped_frame_percent",
           "latest_rtt_ms", "recent_received_video_mbps")


def read_client(path):
    with zipfile.ZipFile(path) as z:
        if z.getinfo("report.json").file_size > LIMIT:
            raise ValueError("report.json is too large")
        return json.loads(z.read("report.json"))


def started(report):
    try:
        return datetime.fromisoformat(report["started_utc"].replace("Z", "+00:00")).timestamp()
    except (KeyError, AttributeError, ValueError):
        return None


def nearest_player(client, folder):
    """Closest start time wins. Unreadable records are skipped."""
    best = None
    for path in Path(folder).glob("Player-*.json"):
        try:
            when = started(json.loads(path.read_text()))
        except (OSError, ValueError):
            continue
        if when is not None and started(client) is not None:
            best = min(best or (float("inf"), path), (abs(when - started(client)), path))
    return best[1] if best else None


def build(version, commit):
    return f"{version or 'unknown'} ({commit or 'unknown'})"


def pair(client, player):
    problems = []
    if client.get("kind") != "three_phase_check":
        problems.append("This ZIP is not a three-phase report")
    if client.get("stopped_reason"):
        problems.append(f"Client stopped early: {client['stopped_reason']}")
    phases = client.get("phases", [])
    if [p.get("phase") for p in phases] != list(PHASES):
        problems.append(f"Client measured {len(phases)} of 3 phases")
    for p in phases:
        # A still desktop may supply too few frames. Motion phases may not.
        if p.get("phase") != PHASES[0] and p.get("collection_status") != "passed":
            problems.append(f"Client sample unusable: {p.get('phase')}")
    difference = None
    if player is None:
        problems.append("No player record found on the host")
    else:
        if player.get("outcome") != "complete":
            problems.append(f"Player stopped early: {player.get('outcome')}")
        elif player.get("motion_source_check") != "ready_for_comparison":
            problems.append("The motion source did not hold 60 fps on the host")
        a, b = started(client), started(player)
        if a is None or b is None:
            problems.append("A start time is missing")
        else:
            difference = round(a - b, 3)
            # shortcut: assumes both clocks are within 30 s, use a shared run ID if they are not
            if abs(difference) > 30:
                problems.append("Start times are over 30 s apart: different runs or a wrong clock")
    hosts = [p.get("host", {}) for p in phases] + [client.get("host", {})]
    host = next((h for h in hosts if h.get("host_version")), {})
    return {
        "verdict": "inconclusive" if problems else "comparable",
        "problems": problems,
        "client": build(client.get("client_version"), client.get("client_commit")),
        "host": build(host.get("host_version"), host.get("host_commit")),
        "start_difference_s": difference,
        "phases": [{"phase": p.get("phase"), **{m: p.get("measured", {}).get(m) for m in METRICS}}
                   for p in phases],
    }


def main(args):
    if not 1 <= len(args) <= 2:
        print("Usage: compare.py Three-phase-*.zip [folder with Player-*.json]", file=sys.stderr)
        return 2
    folder = args[1] if len(args) == 2 else Path.home() / "Downloads" / "VibeLight" / "Benchmarks"
    client = read_client(args[0])
    path = nearest_player(client, folder)
    result = pair(client, json.loads(path.read_text()) if path else None)
    result["player_record"] = path.name if path else None
    print(json.dumps(result, indent=2))
    print("null means not measured. Software counters only: no controller-to-screen latency, packet loss or gaming result.",
          file=sys.stderr)
    return 0 if result["verdict"] == "comparable" else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
