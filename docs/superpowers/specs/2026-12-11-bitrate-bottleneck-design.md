# Bitrate bottleneck check — design

Date: 2026-12-11. Repos: Vibelight (client, `vibelight-master`) and Vibebeam (host, `vibebeam`).

## Why

Streams from the home PC (Vibebeam host) to the work computer (Vibelight client) top out at a
bitrate lower than expected. The user wants to know where the limit is. Video only flows home → work,
so the question is which of three things caps it:

1. the home internet **upload**,
2. the work internet **download** (including the work firewall or proxy),
3. the **route between** the two networks (ISP peering, VPN, shaping).

Measuring home → work alone can't tell these apart. Each end also has to measure its own internet
speed against a neutral public server, and the results get compared.

## Goals

- One action in Vibelight, run **before connecting** (no stream active), that takes about 30 seconds and shows:
  - home → work speed (the stream's direction),
  - work → home speed (mic, file uploads),
  - home internet upload and download (measured by the host against Cloudflare),
  - work internet download and upload (measured by Vibelight against Cloudflare),
  - a plain verdict naming the limit, plus a suggested stream bitrate.
- Works with an older host: the work-end numbers still show, with "update Vibebeam on the host to test
  the home end".

## Non-goals

- Testing during a stream (decided: before connecting only).
- Keeping a history of results or running on a schedule.
- Latency/jitter beyond what the existing "Test Network" already reports.
- Changing how streaming itself picks or adapts bitrate.

## Anti-goals (a failure even if it works)

- Disturbing a stream someone has open on the host. The host refuses while any stream is active.
- Blaming a part it couldn't measure. A failed or skipped measurement shows as "not measured", and the
  verdict says what it can't judge.
- Leaving load running: every measurement stops at its time limit, and Cancel stops it straight away.

## Constraints

- Host speed-test endpoints live on the paired HTTPS server (`src/nvhttp.cpp`), next to
  `/actions/upload` and `/actions/download`. Only paired clients can use them.
- The host's request body limit is `max_request_streambuf_size = file_upload_max_bytes + 64 KiB`.
  SimpleWeb buffers a whole POST body in memory, so upload chunks must stay well under that.
- The host already links libcurl (`src/httpcommon.cpp`); Vibelight already uses
  `QNetworkAccessManager` (`app/backend/autoupdatechecker.cpp`) and NvHTTP's client-certificate setup.
- The tests are TCP; the stream itself is UDP. Results are a close estimate, not exact. Some work
  networks treat UDP differently, and the dialog says so in one line.
- Third-party traffic: both public IPs are visible to Cloudflare (speed.cloudflare.com). The user
  agreed to testing both ends; the dialog names the service.

## Approaches considered

| Approach | Trade-off | Outcome |
|---|---|---|
| **A. Before connecting, from the PC list** | Clean numbers (no video competing). Means disconnecting to test. | **Picked by the user.** |
| B. During a stream, from the in-stream Tools menu | No disconnect, but ~25 s of stutter, and the stream's own traffic skews every reading. | Rejected. |
| C. Passive only (read the stream's existing stats) | No extra traffic, but it can't tell home from work. | Rejected: doesn't answer the question. |

## Design

### Host (Vibebeam)

New endpoints on the HTTPS server, all requiring a paired client with `PERM::_allow_view`:

- `GET /actions/speedtest/down?bytes=N` streams N bytes (capped at 256 MiB) of incompressible data
  from one pre-filled 64 KiB random buffer. Sent in chunks with the same
  `response->send(callback)` pattern as `sendHostFileChunk`, with Content-Length and `Cache-Control: no-store`.
- `POST /actions/speedtest/up` accepts a body of up to 16 MiB, drops it, and returns the byte count.
- `GET /actions/speedtest/internet` makes the host run its own Cloudflare test with libcurl (download from
  `https://speed.cloudflare.com/__down?bytes=…`, upload to `https://speed.cloudflare.com/__up`), 6 seconds
  for each direction. It returns JSON `{ "up_mbps": x, "down_mbps": y, "error": "" }`. It runs on a worker
  thread so it doesn't block the HTTPS server, and answers when that thread finishes.
- Guards on all three:
  - `409` while any stream session is active (`rtsp_stream::get_all_session_uuids()` not empty);
  - `429` while another speed test is running (one at a time, host-wide);
  - logged at info level, one line per test, not per chunk.

### Client (Vibelight)

- New PC context-menu item **"Find the bottleneck"** under "Test Network". It shows when the PC is online
  and paired, and opens a dialog right away showing progress.
- It runs off the UI thread, in this order:
  1. Work internet via Cloudflare: download, then upload.
  2. Home → work: parallel `GET /actions/speedtest/down`.
  3. Work → home: repeated parallel `POST /actions/speedtest/up` with 8 MiB bodies.
  4. Home internet: `GET /actions/speedtest/internet`.
- Measuring a leg: 4 connections at once for 6 seconds. The first second is ignored (TCP warm-up), and
  the rest is reported in Mbps. Host legs use the same client certificate / `QSslConfiguration` as NvHTTP.
- If the host returns `404` (old host), steps 2–4 show "update Vibebeam on the host"; `409` shows
  "a stream is open on this host"; `429` shows "another test is running".
- **Cancel** aborts the pending requests and closes the dialog.

### Verdict (pure function, unit-tested in `app/streaming/vibelight_logic.h` / `tests/logic_tests.cpp`)

The inputs are the six speeds, each optional. `path = home→work`, `edge = min(home upload, work download)`.

- If `path` wasn't measured: "Couldn't reach the host; only the work end was tested."
- If `path ≥ 0.8 × edge`, the edge is the limit. The verdict names the smaller one:
  - "Home internet upload is the limit (X Mbps)"; or
  - "Work internet download is the limit (Y Mbps)". The work end's Cloudflare test goes through the same
    work firewall/proxy as the stream, so this covers the work network too.
- If `path < 0.5 × edge`: "The route between home and work is the limit". Possible causes: ISP routing,
  VPN, the work firewall throttling long transfers.
- In between: "Mostly the route between home and work, with home upload/work download close behind."
- If an edge measurement is missing, it is left out of `edge`, and the verdict says which end wasn't checked.
- Suggested bitrate = 80% of `path`, rounded down to 5 Mbps (headroom for the video's own overhead
  and for FEC).

### Dialog

Four rows, each with a value and a bar scaled to the largest value:

```
Home → work (stream)      42 Mbps  ████████░░░░
Home internet upload      45 Mbps  █████████░░░
Work internet download   480 Mbps  ████████████
Work → home               38 Mbps  ███████░░░░░
Verdict: Home internet upload is the limit (45 Mbps).
Suggested stream bitrate: 30 Mbps   [Use for this PC]
Speeds measured with TCP; the stream uses UDP. Internet speeds measured by speed.cloudflare.com.
```

The four other speeds (home download, work upload) are shown in a smaller "Details" line.

## Calls made by the designer (check these)

- **[Use for this PC]** saves the suggested bitrate into this PC's streaming profile
  (`saveProfileForComputer`). It is only saved when the user clicks it.
- Leg timings (4 connections, 6 seconds, ignore the first second) and the 0.8 / 0.5 thresholds.
- The host refuses during any active stream, not only this client's.
- 256 MiB / 16 MiB caps on the host endpoints.

## Left to the builder

- Exact QML layout and styling, matching the existing Test Network dialog.
- How the host's worker thread hands its result back to the SimpleWeb response.
- Cloudflare request details (byte sizes per request, user agent: a generic name, no user data).
