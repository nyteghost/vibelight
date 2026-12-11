# Bitrate Bottleneck Check Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A "Find the bottleneck" action in Vibelight's PC list that measures home↔work speed and each end's internet speed, then names the limit and suggests a bitrate.

**Architecture:** Vibebeam gets three paired-only HTTPS endpoints (`/actions/speedtest/down`, `/up`, `/internet`) backed by a small tested `src/speedtest.*` module. Vibelight gets tested pure logic in `vibelight_logic.h` (rate meter, verdict), network glue in NvHTTP plus a Cloudflare client, a ComputerModel entry point, and a QML dialog.

**Tech Stack:** Vibebeam: C++23, SimpleWeb HTTPS server, libcurl, GTest/CTest (gcc-14, Ninja). Vibelight: C++17, Qt 6 (QNetworkAccessManager, QML), qmake; logic tests built with plain g++ as in `.github/workflows/build.yml:75`.

**Spec:** `docs/superpowers/specs/2026-12-11-bitrate-bottleneck-design.md` (Vibelight repo).

## Global Constraints

- Before connecting only; the host refuses with `409` while any stream session is active (`rtsp_stream::get_all_session_uuids()` not empty).
- One speed test at a time host-wide; a second gets `429`.
- Paired clients only, permission `PERM::_allow_view`.
- `down` cap: 256 MiB per request. `up` body cap: 16 MiB per request. Client upload bodies: 8 MiB.
- Each leg: 4 parallel connections, 6 s, first 1 s ignored; Mbps = bits / seconds / 1e6.
- Host internet test: Cloudflare `https://speed.cloudflare.com/__down?bytes=…` and `https://speed.cloudflare.com/__up`, 6 s per direction; reply JSON `{ "up_mbps": x, "down_mbps": y, "error": "" }`.
- Verdict thresholds: `path ≥ 0.8 × edge` → edge is the limit; `path < 0.5 × edge` → route; between → mostly route. Suggested bitrate = 80% of `path`, rounded down to a multiple of 5 Mbps.
- Host logs one info line per test, never per chunk. Cloudflare requests use a generic user agent (`Vibelight-speedtest` / `Vibebeam-speedtest`) and carry no user data.
- Dialog copy must include: "Speeds measured with TCP; the stream uses UDP. Internet speeds measured by speed.cloudflare.com."
- Old host (`404`): still show the work-end numbers, with "Update Vibebeam on the host to test the home end."

## Review Focus

1. **Cancel mid-test**: closing the dialog must abort every outstanding request within ~1 s and must not emit a late result into a reopened dialog (generation counter, as `m_MonitorRequestGenerations` does). Test: Task 6 step 3.
2. **Host gone mid-test** (sleep, network drop): each leg stops at its 6 s deadline (the internet leg at its 20 s timeout) and is reported "not measured", never 0 Mbps. Test: Task 4 `testRateMeterNoBytes` and Task 5's manual check.
3. **Stream started during a test**: the admission guard is taken once per test, so a stream that starts mid-test is not blocked, and the test ends at its time limit anyway. Test: Task 1 `AdmissionReleasesOnEnd`.
4. **Very slow links** (< 1 Mbps): with nothing past warm-up, the meter falls back to the whole window instead of reporting 0. Test: Task 1 `RateMeterFallsBackWhenOnlyWarmup` and Task 4 mirror.
5. **Malformed `bytes=`** (missing, 0, negative, huge, non-numeric): `down` answers `400` for invalid values and clamps huge ones to 256 MiB. Test: Task 1 `ParseDownBytes`.

---

## Part A — Vibebeam (repo `~/work/projects/vibebeam`)

### Task 1: Speed-test logic module

**Files:**
- Create: `src/speedtest.h`, `src/speedtest.cpp`
- Modify: `cmake/compile_definitions/common.cmake` (add both next to `src/mic_mixer.*`, ~line 159)
- Test: `tests/unit/test_speedtest.cpp`; register in `tests/CMakeLists.txt` as `test_fast_speedtest` (copy the `test_fast_mic_mixer` block at ~line 473, `PRODUCT_SOURCES src/speedtest.cpp`, `LINK_LIBRARIES GTest::gtest`)

**Interfaces:**
- Produces (namespace `speedtest`):
  - `constexpr std::uint64_t down_max_bytes = 256ull << 20; constexpr std::uint64_t up_max_bytes = 16ull << 20;`
  - `std::optional<std::uint64_t> parse_down_bytes(std::string_view arg);` — empty/non-numeric/0/negative → `nullopt`; above cap → cap.
  - `enum class admission_e { ok, busy, streaming };`
  - `class admission_t { public: admission_e try_begin(std::size_t active_sessions, const std::string &client_id); void end(const std::string &client_id); };` — thread-safe (mutex). A test belongs to one client: while it holds requests open, more requests from the **same** client are admitted (reference count, since Vibelight opens 4 connections at once); another client gets `busy`. `streaming` wins over `busy`. `end` with a client that holds nothing is a no-op.
  - `admission_t &admission();` — process-wide instance.
  - `class rate_meter_t { public: rate_meter_t(std::chrono::steady_clock::time_point start, std::chrono::milliseconds warmup); void add(std::uint64_t bytes, std::chrono::steady_clock::time_point now); std::optional<double> mbps(std::chrono::steady_clock::time_point now) const; };` — counts only bytes after `start + warmup`; if none, falls back to all bytes over the whole window; `nullopt` when there are no bytes at all.
  - `const std::array<char, 64 * 1024> &payload();` — filled once with random bytes (`std::mt19937_64`).

- [ ] **Step 1: Write the failing tests** in `tests/unit/test_speedtest.cpp`:
  - `ParseDownBytes`: `"1048576"→1048576`, `""→nullopt`, `"0"→nullopt`, `"-5"→nullopt`, `"abc"→nullopt`, `"999999999999"→down_max_bytes`.
  - `AdmissionStreamingWins`: `try_begin(1,"a")==streaming`; `try_begin(0,"a")==ok`; `try_begin(0,"b")==busy`; `try_begin(1,"b")==streaming`.
  - `AdmissionSameClientShares`: `try_begin(0,"a")` four times all `ok`; `try_begin(0,"b")==busy` until `end("a")` has been called four times, then `ok`.
  - `AdmissionReleasesOnEnd`: `try_begin(0,"a")`, `end("a")`, then `try_begin(0,"b")==ok`; `end("zzz")` on a client holding nothing changes nothing.
  - `RateMeterIgnoresWarmup`: start t0, warmup 1 s; `add(10'000'000, t0+500ms)`, `add(6'000'000, t0+2s)`, `add(6'000'000, t0+3s)`; `mbps(t0+3s)` ≈ `12e6*8/2/1e6 = 48.0` (±0.01).
  - `RateMeterFallsBackWhenOnlyWarmup`: only `add(1'000'000, t0+500ms)`; `mbps(t0+2s)` ≈ `4.0`.
  - `RateMeterNoBytes`: `mbps(t0+6s) == nullopt`.
  - `PayloadIsNotZeros`: `std::count(payload().begin(), payload().end(), 0) < 1024`.
- [ ] **Step 2: Run and see it fail**
  Run: `cmake -B build && ninja -C build test_fast_speedtest` → Expected: compile error, `src/speedtest.h` not found.
- [ ] **Step 3: Implement** the interfaces above in `src/speedtest.{h,cpp}`.
- [ ] **Step 4: Run and see it pass**
  Run: `ninja -C build test_fast_speedtest && ctest --test-dir build -R '^test_fast_speedtest$' --output-on-failure` → Expected: `100% tests passed`.
- [ ] **Step 5: Commit** `feat(speedtest): add speed-test admission, rate meter and payload`

### Task 2: `down` and `up` endpoints

**Files:**
- Modify: `src/nvhttp.cpp` (handlers next to `downloadHostFile` ~line 7433; routes next to `/actions/download` ~line 8300)
- Test: `tests/unit/test_speedtest_routes.py`, registered in `tests/CMakeLists.txt` as `test_component_speedtest_routes` (`LABELS "component"`, like `test_component_linux_kms_encoder_tiers` ~line 1772, args `${SUNSHINE_TEST_REPOSITORY_ROOT}`)

**Interfaces:**
- Consumes: Task 1 `speedtest::parse_down_bytes`, `admission()`, `payload()`, `up_max_bytes`.
- Produces: routes `GET ^/actions/speedtest/down$` → `speedTestDown`, `POST ^/actions/speedtest/up$` → `speedTestUp`.

- [ ] **Step 1: Write the failing test.** A source-contract script, like the existing component tests, that reads `src/nvhttp.cpp` and asserts:
  - both routes are registered on `https_server`;
  - the bodies of `speedTestDown`/`speedTestUp` (extracted with a `method()` helper like `test_kms_encoder_tiers.py`) each contain `has_client_perm(`, `PERM::_allow_view`, `speedtest::admission().try_begin(rtsp_stream::get_all_session_uuids().size(),`, `client_error_conflict` and `client_error_too_many_requests`;
  - `speedTestUp` checks `request->content.size() > speedtest::up_max_bytes` before reading the body;
  - `speedTestDown` sends with `response->send(` and sets `Content-Length`.
- [ ] **Step 2: Run, see it fail.** `ctest --test-dir build -R speedtest_routes --output-on-failure` → `ValueError`/assertion: `speedTestDown` not found.
- [ ] **Step 3: Implement** both handlers:
  - `down`: 400 on a bad `bytes`, 409/429 from admission, then stream `payload()` chunks with a `std::shared_ptr` state like `host_file_stream_t`. Call `admission().end(client_id)` when the last chunk is sent or a send fails (a state destructor is the simplest place).
  - `up`: admission, 413 if over the cap, otherwise reply `200` with body `{"bytes":N}` and `end(client_id)`.
  - One `BOOST_LOG(info)` line per request: client name, direction and bytes.
- [ ] **Step 4: Run, see it pass**, then `ninja -C build` → Expected: build succeeds and the routes test passes.
- [ ] **Step 5: Commit** `feat(speedtest): add host down/up speed-test endpoints`

### Task 3: `internet` endpoint (host's Cloudflare test)

**Files:**
- Modify: `src/speedtest.h/.cpp` (add `internet_result_t` + `run_internet_test`), `src/nvhttp.cpp` (handler + route)
- Test: extend `tests/unit/test_speedtest.cpp`; extend `test_speedtest_routes.py`

**Interfaces:**
- Produces:
  - `struct internet_result_t { std::optional<double> up_mbps, down_mbps; std::string error; };`
  - `using transfer_fn = std::function<void(bool upload, std::chrono::steady_clock::time_point deadline, const std::function<void(std::uint64_t)> &on_bytes)>;`
  - `internet_result_t run_internet_test(const transfer_fn &transfer, std::chrono::seconds per_direction = std::chrono::seconds(6));` — runs download then upload. Each gets a `rate_meter_t` with a 1 s warm-up, and a direction with no bytes gets an `error` mentioning it.
  - `speedtest::transfer_fn curl_speedtest_transfer();` in `src/nvhttp.cpp` (keeps `speedtest.cpp` free of curl) — real libcurl: download from `__down?bytes=100000000` with a write callback that calls `on_bytes`; upload POSTs `payload()` repeatedly to `__up` with a read callback that counts bytes. Both stop through `CURLOPT_XFERINFOFUNCTION` returning non-zero after `deadline`. User agent `Vibebeam-speedtest`.
  - Route `GET ^/actions/speedtest/internet$` → `speedTestInternet`: perm + admission as in Task 2. It runs `run_internet_test(curl_transfer())` on a `std::thread` (detached) and writes the JSON response from that thread, calling `admission().end(client_id)` after.

- [ ] **Step 1: Write the failing tests:**
  - `InternetTestUsesFakeTransfer` with `per_direction = std::chrono::seconds(2)`: the fake sleeps 1.1 s, reports 12'000'000 bytes, then sleeps until `deadline` for download; it reports nothing for upload. Expect `down_mbps` within 15% of `12e6*8/1.0/1e6 = 96.0` (the window after warm-up is 1 s), `up_mbps == nullopt`, and `error` containing `"upload"`.
  - Routes test: `speedTestInternet` registered and contains the same perm/admission strings plus `std::thread`.
- [ ] **Step 2: Run, see it fail** (unknown `run_internet_test`).
- [ ] **Step 3: Implement** `run_internet_test` in `speedtest.cpp`, and `curl_speedtest_transfer()` plus the handler and route in `nvhttp.cpp`.
- [ ] **Step 4: Run, see it pass.** Then `ninja -C build` and the full `ctest --test-dir build -j8`; expected: only `regression_playnite_connector_lifecycle` fails (known: .NET pack missing). The real Cloudflare path is checked live in Task 7.
- [ ] **Step 5: Commit** `feat(speedtest): host internet speed test via Cloudflare`

## Part B — Vibelight (repo `~/work/projects/vibelight-master`)

### Task 4: Rate meter and verdict logic

**Files:**
- Modify: `app/streaming/vibelight_logic.h` (inside `namespace vibelight`, before the closing brace ~line 385; add `#include <optional>` and `#include <cmath>`)
- Test: `tests/logic_tests.cpp` (new functions registered in `main`)

**Interfaces:**
- Produces:
  - `class RateMeter { public: RateMeter(uint64_t startMs, uint64_t warmupMs); void add(uint64_t bytes, uint64_t nowMs); std::optional<double> mbps(uint64_t nowMs) const; };` — same semantics as the host's `rate_meter_t`.
  - `struct BottleneckInputs { std::optional<double> homeToWork, workToHome, homeUp, homeDown, workUp, workDown; };`
  - `struct BottleneckVerdict { enum Limit { NotMeasured, HomeUpload, WorkDownload, Route, MostlyRoute }; Limit limit; std::string text; int suggestedMbps; };` (`suggestedMbps` is 0 when `homeToWork` is missing)
  - `BottleneckVerdict analyzeBottleneck(const BottleneckInputs& in);`
- Verdict text (exact copy):
  - no path: `"Couldn't reach the host; only the work end was tested."`
  - HomeUpload: `"Home internet upload is the limit (%d Mbps)."`
  - WorkDownload: `"Work internet download is the limit (%d Mbps)."`
  - Route: `"The route between home and work is the limit (ISP routing, VPN, or work firewall throttling)."`
  - MostlyRoute: `"Mostly the route between home and work, with home upload or work download close behind."`
  - Path present and both edges missing: `"Only the home-to-work speed was measured; neither end's internet speed was checked."` (limit `NotMeasured`).
  - One edge missing: append `" The home end wasn't checked."` or `" The work end wasn't checked."`.
  - Ties (`homeUp == workDown`) name the home upload.

- [ ] **Step 1: Write the failing tests:**
  - `testRateMeterWarmup` / `testRateMeterFallback` / `testRateMeterNoBytes`, mirroring Task 1's values (48.0, 4.0, nullopt).
  - `testBottleneckHomeUpload`: `{homeToWork 42, homeUp 45, workDown 480}` → `HomeUpload`, text `"Home internet upload is the limit (45 Mbps)."`, `suggestedMbps == 30`.
  - `testBottleneckWorkDownload`: `{90, homeUp 900, workDown 100}` → `WorkDownload`, `suggestedMbps == 70`.
  - `testBottleneckRoute`: `{20, homeUp 500, workDown 500}` → `Route`, `suggestedMbps == 15`.
  - `testBottleneckMostlyRoute`: `{300, homeUp 500, workDown 900}` → `MostlyRoute` (`300 / 500 = 0.6`).
  - `testBottleneckNoPath`: `{workDown 500}` → `NotMeasured`, `suggestedMbps == 0`, the no-path text.
  - `testBottleneckOneEdgeMissing`: `{40, workDown 45}` → `WorkDownload`, text ends `" The home end wasn't checked."`.
- [ ] **Step 2: Run, see it fail:** `g++ -std=c++17 -Wall -Wextra -Werror -I app tests/logic_tests.cpp -o /tmp/claude-1000/s/367940797310/scratchpad/logic_tests` → compile error: `RateMeter` not declared.
- [ ] **Step 3: Implement** in `vibelight_logic.h` (header-only, like the rest of the file).
- [ ] **Step 4: Run, see it pass:** same command, then `./logic_tests` → `0 failures`.
- [ ] **Step 5: Commit** `feat(bottleneck): rate meter and bottleneck verdict logic`

### Task 5: Network legs (host and Cloudflare)

**Files:**
- Create: `app/backend/speedtest.h`, `app/backend/speedtest.cpp` (add to `app/app.pro` SOURCES/HEADERS next to `nvhttp.*`)
- Modify: none in NvHTTP. The new class builds its own requests with `IdentityManager::get()->getSslConfig()` and the host's HTTPS base URL, the same way `NvHTTP` does (`app/backend/nvhttp.cpp:684-693`, including `Http2AllowedAttribute=false`).

**Interfaces:**
- Consumes: Task 4 `vibelight::RateMeter`.
- Produces:
  - `struct SpeedLeg { std::optional<double> mbps; int httpStatus = 0; QString error; };`
  - `class SpeedTester : public QObject` with blocking methods that run their own `QEventLoop` (called from a worker thread, as `getMonitors` is):
    - `SpeedTester(QUrl hostHttpsBase, QString uniqueId);`
    - `SpeedLeg hostDown(int seconds = 6, int connections = 4);` → parallel `GET /actions/speedtest/down?bytes=268435456&uniqueid=…`, counting `readyRead` bytes into one `RateMeter`; it aborts every reply at the deadline.
    - `SpeedLeg hostUp(int seconds = 6, int connections = 4);` → each connection loops `POST /actions/speedtest/up` with an 8 MiB random body, counting `uploadProgress` deltas.
    - `bool hostInternet(SpeedLeg& up, SpeedLeg& down);` → `GET /actions/speedtest/internet`, timeout 20 s, parses the JSON.
    - `SpeedLeg cloudflareDown(int seconds = 6, int connections = 4);` / `SpeedLeg cloudflareUp(...)` → `https://speed.cloudflare.com/__down?bytes=100000000` / `__up`, with user agent `Vibelight-speedtest`.
    - `void cancel();` — thread-safe, sets an atomic flag; every loop checks it every 100 ms and aborts its replies.
  - Status mapping: the first non-200 status wins and is kept in `httpStatus` (404 / 409 / 429 drive dialog text in Task 6). A leg with no bytes has `mbps` empty and `error` set.

- [ ] **Step 1: No unit test for the socket glue**: the measurement math is covered by Task 4, and the plan checks this task manually against a real host in Task 7. Write the class.
- [ ] **Step 2: Build:** `cd build-linux && qmake6 ../moonlight-qt.pro CONFIG+=release && make -j16` → Expected: no errors or warnings in `speedtest.cpp`.
- [ ] **Step 3: Commit** `feat(bottleneck): host and Cloudflare speed legs`

### Task 6: ComputerModel entry point

**Files:**
- Modify: `app/gui/computermodel.h` (Q_INVOKABLEs ~line 66, signals, a `QHash<QString, quint64> m_BottleneckGenerations` next to `m_MonitorRequestGenerations`, and `QPointer<SpeedTester> m_BottleneckTester`), `app/gui/computermodel.cpp` (pattern: `chooseMonitorForComputer` ~line 376)

**Interfaces:**
- Consumes: Task 5 `SpeedTester`; Task 4 `analyzeBottleneck`.
- Produces (QML-facing):
  - `Q_INVOKABLE void findBottleneckForComputer(int computerIndex);`
  - `Q_INVOKABLE void cancelBottleneck();`
  - signal `bottleneckProgress(QString step);` with steps, in order: `"Testing work internet…"`, `"Testing home → work…"`, `"Testing work → home…"`, `"Testing home internet…"`.
  - signal `bottleneckCompleted(QVariantMap result);` keys: `homeToWork, workToHome, homeUp, homeDown, workUp, workDown` (double, `-1` when not measured), `hostNote` (QString, empty or one of: `"Update Vibebeam on the host to test the home end."` for 404, `"A stream is open on this host. Close it and try again."` for 409, `"Another speed test is running on this host."` for 429), `verdict` (QString), `suggestedMbps` (int), `uuid` (QString).
- Behaviour: a worker on `QThreadPool` runs the legs in the spec's order. If a host leg returns 404/409/429, the remaining host legs are skipped. Results are posted back with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` and dropped if the generation for that uuid changed (cancel or a newer run).

- [ ] **Step 1: Build** and check that `findBottleneckForComputer` compiles.
- [ ] **Step 2: Check cancel by hand:** start a test, then call `cancelBottleneck()` within 2 s. Expect no `bottleneckCompleted` signal and every reply aborted within 1 s (watch the `[speedtest]` qInfo lines; log one line per leg start/end).
- [ ] **Step 3: Commit** `feat(bottleneck): run the bottleneck check from the PC list model`

### Task 7: Dialog, menu item and "Use for this PC"

**Files:**
- Create: `app/gui/BottleneckDialog.qml` (structure like `testConnectionDialog` in `app/gui/PcView.qml:613`)
- Modify: `app/gui/PcView.qml` (menu item after "Test Network" ~line 396, `visible: model.online && model.paired`; dialog instance; signal connections next to line 162), `app/qml.qrc` (add the file)

**Interfaces:**
- Consumes: Task 6 signals and invokables; existing `computerModel.profileForComputer(index)` / `saveProfileForComputer(uuid, values, enabled)` (`bitrateKbps` key).
- Layout: the four main rows (Home → work (stream), Home internet upload, Work internet download, Work → home), each with a value and a bar scaled to the largest value; "Not measured" when the value is `-1`. Then a Details line with home download and work upload, then `hostNote` if set, the verdict, "Suggested stream bitrate: N Mbps", a **Use for this PC** button (hidden when `suggestedMbps == 0`), and the footnote copy from Global Constraints. While running: the current progress step and a **Cancel** button. Closing the dialog calls `cancelBottleneck()`.
- **Use for this PC:** read `profileForComputer(index)`, set `bitrateKbps = suggestedMbps * 1000`, and call `saveProfileForComputer(uuid, values, true)`. A non-empty return string is shown as the error; otherwise show "Saved for this PC."

- [ ] **Step 1: Build** and run Vibelight.
- [ ] **Step 2: Live check against the home host** (needs Part A deployed on the host):
  - all six numbers appear and the verdict reads sensibly;
  - running it while a stream is open shows the 409 note;
  - pointing it at an older host shows the 404 note and the work-end numbers;
  - **Use for this PC** changes the bitrate shown in the Profile dialog.
- [ ] **Step 3: Rerun the CI logic tests** (the `build.yml` commands) → all pass.
- [ ] **Step 4: Commit** `feat(bottleneck): Find the bottleneck dialog`

### Task 8: Wrap-up

- [ ] Vibebeam: full `ctest -j8` (only the known Playnite failure). Vibelight: the full qmake build and all logic tests.
- [ ] Update `~/work/projects/_knowledge/Projects/vibelight-master/notes/2026-12-11-efficiency-review.md` with the outcome.
- [ ] Push both `master` branches only when green, per the earlier "push when green" instruction.
