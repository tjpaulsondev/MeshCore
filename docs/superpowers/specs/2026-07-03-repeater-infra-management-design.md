# Design: Repeater Infrastructure Management (WiFi + Network API + Metric Export)

- **Status:** Draft for review
- **Date:** 2026-07-03
- **Target hardware:** Station G2 (ESP32-S3, 16 MB flash, PSRAM, SX1262, WiFi)
- **Target firmware:** `examples/simple_repeater` (env `Station_G2_repeater`)
- **Base branch:** `dev` (upstream `meshcore-dev/MeshCore`); work held in fork `tjpaulsondev/MeshCore`
- **Fork intent:** upstream-clean & generic — no PotatoMesh assumptions in code; endpoint/URL/token are runtime config

---

## 1. Goal

Turn a MeshCore repeater into a network-manageable infrastructure node:

1. **WiFi connectivity** so the node is reachable on the LAN.
2. **A network command API** to query and control the node (authenticated HTTP/JSON REST).
3. **Metric export** — the node pushes its metrics to the PotatoMesh collector as JSON over HTTP.
4. All of it **hardened** (input validation, error handling, security) and **fully unit-tested**.

Decisions (locked with the user):

| Axis | Decision |
| --- | --- |
| Metric transport | Node runs an HTTP(S) client and **POSTs JSON directly** to PotatoMesh `/api/*` (Path B). UDP rejected: PotatoMesh ingests HTTP+Bearer, not UDP. |
| Command API | **Authenticated HTTP/JSON REST** on the node. |
| Fork intent | **Upstream-clean & generic**; PotatoMesh URL/token are config. |
| Auth | **Bearer token** for the API + reuse the existing **admin-password/ACL** for mutating ops. |
| Sequencing | **Foundation first**: test harness + security fixes before feature work. |
| Export scope (v1) | telemetry, neighbors, nodes+positions, **and traces**. |
| Locality | Push branches to **fork only** (draft PRs for Copilot); never upstream. |

---

## 2. What already exists (grounding — do not rebuild)

Established by source analysis (`src/`, `examples/simple_repeater/`, `docs/`, `variants/station_g2/`):

- **Command surface #1 — Companion binary protocol** (`companion_radio`): ~50 `CMD_*`/`RESP_*`/`PUSH_*`
  opcodes over serial/BLE/**WiFi-TCP** (`SerialWifiInterface`). Includes `CMD_GET_STATS` (56).
  **No ACL, no auth on the TCP path** (open `:5000`). Not compiled into the repeater.
- **Command surface #2 — CommonCLI text commands** (`simple_repeater`): text commands via local USB
  serial and over-mesh encrypted admin, gated by **`ClientACL`** (password → ADMIN/GUEST role, ECDH
  shared secret, monotonic-timestamp replay guard). Both paths converge on
  `MyMesh::handleCommand(sender_ts, cmd, reply)`; `sender_ts == 0` ⇒ local-serial-only commands.
  **No network transport is wired to this path today.**
- **Repeater runtime:** single-threaded Arduino superloop, **no RTOS tasks**. Already links
  **ESPAsyncWebServer + AsyncTCP + AsyncElegantOTA** (the OTA path in `ESP32Board.cpp`, active because
  `ADMIN_PASSWORD` is defined). `MAX_NEIGHBOURS=50` is set for this env.
- **Metrics already computed** (`RepeaterStats`, assembled on demand in `MyMesh::handleRequest`):
  battery mV, uptime, queue length, noise floor, last RSSI, last SNR (×4), TX/RX airtime seconds,
  sent/recv flood/direct counts, error flags, dup counts, radio packet totals + recv errors.
- **Neighbours:** `NeighbourInfo{ id, heard_timestamp, snr×4 }` table; already serialized as
  `!hex:secs_ago:snr`. Scope is repeater-neighbours only (`onAdvertRecv` stores only zero-hop
  `ADV_TYPE_REPEATER`).
- **Traces:** `PAYLOAD_TYPE_TRACE` (0x09) collects per-hop SNR; the repeater **stamps and forwards**
  but does not assemble (the initiator does, via `onTraceRecv` → `PUSH_CODE_TRACE_DATA`).
- **Identity/position:** full 64-hex pubkey, node name, lat/lon (×1e6), role (`ADV_TYPE`),
  freq/sf/bw/cr all present. `(0,0)` no-fix sentinel is representable.
- **Test harness:** `[env:native]` (GoogleTest), `pio test -e native -vv`, **required PR check**.
  Compiles only `src/Utils.cpp` + one test. Mocks (`SHA256`, `AES`, `Stream`) are no-ops.
- **JSON precedent:** `StatsFormatHelper.h` already builds JSON in-firmware (internal schema).

## 3. What is missing (the actual work)

1. No WiFi/network command plane on the repeater; WiFi creds are compile-time only, no validation,
   no runtime setter.
2. Metrics are never emitted as PotatoMesh JSON; no HTTP client / push loop.
3. `channel_utilization`, `air_util_tx`, `battery_level` derivations are not computed
   (raw counters exist; `MyMesh.cpp:208` has a TODO for the channel-util window).
4. **Per-packet RSSI is not stored** (only radio-global `getLastRSSI()`); no `Packet::_rssi`.
   Needed for `traces.rssi` / `messages.rssi`.
5. Trace assembly does not happen on a forwarding repeater (no `onTraceRecv` override).
6. Testing is a stub (one file, per-file `main()`); no host tests for the pure logic we add.
7. Three **pre-existing crafted-packet over-reads** (in scope per `SECURITY.md`):
   - `Packet::readFrom` copies `bl` path bytes without checking `i + bl <= len` (`Packet.cpp:77-78`).
   - `AdvertDataParser` dereferences/`memcpy`s ~12 bytes **before** its length guard
     (`AdvertDataHelpers.cpp:37-48`).
   - `handleAnonRegionsReq/OwnerReq/ClockReq` `memcpy` an attacker-controlled `len × hash_size`
     (max 63×3 = 189) into `reply_path[64]` (`MyMesh.cpp:150-193`).
8. No custom partition table (app capped near ~1.3 MB despite 16 MB flash).

---

## 4. Architecture

### 4.1 Threading model (the load-bearing decision)

The mesh must never block on the network. Isolation by construction:

```
 core 1 (ARDUINO_RUNNING_CORE)          core 0 (event core)
 ┌──────────────────────────┐           ┌──────────────────────────────┐
 │ Arduino loop()           │           │ AsyncTCP task                │
 │  - radio RX/TX, routing  │           │  - ESPAsyncWebServer callbacks│
 │  - CommonCLI, timers     │           │    (inbound REST API)        │
 │  - RepeaterStats (live)  │           │                              │
 └───────────┬──────────────┘           │ MetricPushTask (new)         │
             │ snapshotStats()          │  - periodic snapshot         │
             │  (brief portMUX crit.)   │  - build JSON off snapshot    │
             ▼                          │  - blocking HTTP POST + retry │
      MetricsSnapshot  ◄────────────────┤    to configurable ingest URL │
      (plain struct, copied)            └──────────────────────────────┘
```

Rules:
- The network side **never** reads live mesh structures. `snapshotStats()` copies the counters and
  a bounded neighbour list under a short `portMUX` critical section into a `MetricsSnapshot` POD.
- Inbound REST handlers are async (AsyncTCP task); mutating commands are marshalled onto the mesh
  loop via a small single-slot command mailbox (the loop drains it), so `MyMesh::handleCommand`
  only ever runs on core 1. The HTTP handler waits (with timeout) for the reply slot.
- `MetricPushTask` uses a blocking `HTTPClient`/`WiFiClientSecure`; blocking there is fine.

### 4.2 New components

| Component | File(s) (new) | Pure/host-testable? | Purpose |
| --- | --- | --- | --- |
| Config validators | `src/helpers/net/NetConfigValidate.{h,cpp}` | **Pure** | Validate SSID, WiFi pw, URL, token, interval, port |
| Metrics snapshot | `src/helpers/net/MetricsSnapshot.h` | POD | Copy of counters + neighbour list for the net task |
| PotatoMesh serializers | `src/helpers/net/PotatoMeshJson.{h,cpp}` | **Pure** | Build `/api/*` JSON from a `MetricsSnapshot` |
| Metric derivations | `src/helpers/net/MetricDerive.{h,cpp}` | **Pure** | channel_utilization, air_util_tx, battery_level |
| Canonical id helpers | `src/helpers/net/NodeId.{h,cpp}` | **Pure** | pubkey → `!xxxxxxxx`, shortName, node-number, position id |
| WiFi manager | `src/helpers/esp32/WiFiManager.{h,cpp}` | ESP-only | STA connect, auto-reconnect, status |
| REST API server | `src/helpers/esp32/RepeaterHttpApi.{h,cpp}` | ESP-only | AsyncWebServer routes, auth, JSON I/O |
| Metric push task | `src/helpers/esp32/MetricPushTask.{h,cpp}` | ESP-only | FreeRTOS task, snapshot → POST |

Pure modules have **zero** Arduino/ESP includes and are compiled into `[env:native]`. ESP-only glue
is thin and exercised on-device / via the API.

### 4.3 Config / prefs additions

New runtime prefs (persisted to the existing prefs blob; secrets acceptable at rest per current model,
but token compares are constant-time):

| Key (CLI) | Field | Validation |
| --- | --- | --- |
| `wifi.ssid` | `char wifi_ssid[33]` | 1–32 bytes, printable |
| `wifi.pwd` | `char wifi_pwd[64]` | empty (open) or 8–63 bytes |
| `wifi.enabled` | `bool wifi_enabled` | 0/1 |
| `api.token` | `char api_token[65]` | 16–64 hex/base64url chars |
| `ingest.url` | `char ingest_url[128]` | `http(s)://host[:port]/path`, host required |
| `ingest.token` | `char ingest_token[65]` | 16–64 chars |
| `push.interval` | `uint16 push_interval_s` | 15–3600 s |

CLI: `set/get wifi.ssid|wifi.pwd|wifi.enabled|api.token|ingest.url|ingest.token|push.interval`
(mutating ones admin-gated; secrets read-back masked / local-serial-only).

---

## 5. Network command API (PR3)

Base path `/api/v1`. Auth: `Authorization: Bearer <api.token>` on every route (constant-time
compare). Mutating routes additionally require the node to have an admin password set and map the
call to an ACL-admin-equivalent context.

| Method & path | Auth | Action |
| --- | --- | --- |
| `GET /api/v1/info` | token | self info: pubkey, shortName, name, role, radio params, position, fw ver |
| `GET /api/v1/status` | token | core+radio+packet stats + net last-error/counters (from snapshot) |
| `GET /api/v1/neighbors` | token | neighbour list `[{id, snr, secs_ago}]` |
| `GET /api/v1/config` | token | non-secret config (secrets masked) |
| `PATCH /api/v1/config` | token + admin | set config keys (validated) |
| `POST /api/v1/command` | token + admin | `{"cmd":"advert"}` → bridged to `CommonCLI::handleCommand`; returns `{"reply":"..."}` |
| `POST /api/v1/advert` | token + admin | ergonomic shortcut for a flood advert |
| `POST /api/v1/reboot` | token + admin | reboot |

`POST /command` reuses the **entire** existing CLI surface and its ACL semantics — no per-verb code.
All bodies are size-capped and schema-validated before dispatch.

---

## 6. Metric export → PotatoMesh (PR4 + PR5)

Serializers produce the exact shapes in `meshcore-potato.md`: canonical `!`+4-byte-hex id,
`"protocol":"meshcore"`, `(0,0)` sentinel dropped, deterministic ids, camel/snake as documented.

| Route | Source fields | Notes |
| --- | --- | --- |
| `POST /api/nodes` | pubkey→id/shortName, name, role, lastHeard, position | self upsert; radio meta |
| `POST /api/positions` | node_lat/lon or GPS, position_time | drop `(0,0)`; pseudo-id `SHA256(id:time)` |
| `POST /api/telemetry` | voltage(mV/1000), temperature, uptime_seconds; **derived** channel_utilization, air_util_tx | battery_level omitted on Station G2 (no ADC) |
| `POST /api/neighbors` | `[{neighbor_id, snr}]`, node_broadcast_interval_secs | repeater-scope; snr = stored/4.0 |
| `POST /api/traces` | src, dest, hops[], snr, rssi | **PR5** — needs `onTraceRecv` override + hash→node + `Packet::_rssi` |

Derivations (`MetricDerive`, host-tested):
- `channel_utilization = clamp(100 * rx_air_secs_delta / window_secs, 0, 100)`
- `air_util_tx = clamp(100 * tx_air_secs_delta / window_secs, 0, 100)`
- `battery_level` from mV curve (guarded; skipped when mV == 0)

Push client: POST each record to `ingest.url` with `Bearer ingest.token`; small bounded retry with
backoff; drop-oldest on persistent failure (no unbounded queue). HTTPS via `WiFiClientSecure`
(`setInsecure()` default for trusted LAN; optional cert pinning flag).

---

## 7. PR breakdown (sized, dependency-ordered)

Each PR: own `feature/*` branch off `dev`, pushed to the fork as a draft PR, `pio test -e native`
green + target env builds + Copilot review, before the next starts.

### PR0 — Test harness scale-up  *(foundation)*
- Shared `test/test_main.cpp` (single gtest `main`); refactor `test_tohex.cpp` to drop its `main`.
- Expand `[env:native]` `build_src_filter` to include pure modules under test; add mocks as needed.
- **Tests:** existing toHex still green; add `Utils::fromHex` / `parseTextParts` coverage as the
  pattern-setter. **Acceptance:** `pio test -e native` runs a multi-file suite.

### PR1 — Security hardening + regression tests  *(foundation)*
- Fix the three over-reads with explicit bounds + graceful reject (no behavior change on valid input).
- Split just enough of `Packet` / `AdvertDataParser` parse logic into the native build.
- **Tests:** GoogleTest cases feeding truncated/oversized/malformed buffers that previously over-read;
  assert rejection, no OOB. **Acceptance:** new tests fail before the fix, pass after.

### PR2 — WiFi station + runtime config + partitions
- `NetConfigValidate` (pure) + prefs fields + `set/get wifi.*|api.*|ingest.*|push.*` CLI.
- `WiFiManager` (STA, auto-reconnect, event-driven) wired into the repeater behind `-D WITH_WIFI`.
- New env `Station_G2_repeater_wifi` (adds sources, `board_build.partitions`, WITH_WIFI); stock env
  untouched.
- **Tests:** exhaustive `NetConfigValidate` unit tests — valid, boundary, empty/null, oversize,
  malformed (SSID > 32, pw len 7/64, URL without host, non-hex token, interval 0/99999, embedded
  control chars/`\0`). **Acceptance:** node joins WiFi; bad config rejected with a clear error.

### PR3 — Authenticated HTTP/JSON command API
- `RepeaterHttpApi` (AsyncWebServer routes §5) + bearer middleware (constant-time) + command mailbox
  to the mesh loop + net error counters.
- **Tests:** pure request-validation/auth-decision logic host-tested (token compare, body-size caps,
  JSON field bounds, missing/malformed auth, oversized body). On-device: each route smoke-tested.
- **Acceptance:** `GET /status` returns JSON; unauthorized → 401; `POST /command {"cmd":"advert"}`
  triggers an advert; non-admin token cannot mutate.

### PR4 — Metric export: nodes / positions / telemetry / neighbors
- `MetricsSnapshot`, `snapshotStats()` (portMUX), `NodeId`, `MetricDerive`, `PotatoMeshJson`,
  `MetricPushTask` (core 0).
- **Tests:** `PotatoMeshJson` produces byte-exact shapes for known snapshots; `NodeId` id/shortName/
  node-number/position-id vectors; `MetricDerive` clamping + zero-window + overflow; `(0,0)` sentinel
  drop; empty neighbour list; oversize name truncation.
- **Acceptance:** records appear in PotatoMesh with correct ids/fields; push survives WiFi drop
  (retry/backoff), never stalls the mesh loop (verified: forwarding continues during a POST).

### PR5 — Trace export (+ per-packet RSSI)
- Add `Packet::_rssi` alongside `_snr` (capture in `Dispatcher::checkRecv`); override `onTraceRecv`
  on the repeater; hash→node-number resolution against neighbour/contact roster; `/api/traces` push.
- **Tests:** hash→node resolution (hit/miss/collision), trace assembly from synthetic hop arrays,
  RSSI plumbing, JSON shape incl. `hops[]`.
- **Acceptance:** an initiated/observed trace is exported with correct hop path + per-hop SNR.

### (Docs) — folded into each PR
Update `docs/` (companion/API docs, a new `docs/repeater_network_api.md`) and any changed
`platformio.ini` env docs within the owning PR (per CONTRIBUTING: examples/docs updated with code).

---

## 8. Cross-cutting requirements

### Testing (mandatory)
Every pure module ships with GoogleTest coverage across: valid, boundary, **null/empty**, **oversize**,
**malformed/incorrect-type**, and **injection** inputs. `pio test -e native` must be green before any
`pio run`. Firmware-only glue is validated on-device and via the API.

### Input validation
All untrusted input — HTTP bodies, config values, inbound packets — is validated with explicit guards
and **graceful reject before touching firmware state**, matching the codebase convention (guard →
`return false/0` → drop; no `assert` — `NDEBUG` is global). Numeric fields range-checked; string
fields length- and charset-checked; buffers bounds-checked against declared vs actual length.

### Error handling
Follow the return-code/`bool`/silent-drop convention. Because `MESH_DEBUG` compiles out in release,
the network layer keeps a small **persistent last-error string + per-cause counters** surfaced via
`GET /status` (WiFi disconnects, POST failures, auth rejects, validation rejects). No exceptions/RTTI.

### Security
- Bearer token (constant-time compare) on all API routes; admin-ACL for mutations.
- No new unauthenticated network surface (the open companion TCP path is **not** enabled on the repeater).
- Secrets in prefs/NVS; read-back masked; export gated to local serial.
- Threat model per `SECURITY.md` (crafted radio packets + now crafted HTTP requests in scope).

### Copilot review & locality
- Branches pushed to **`tjpaulsondev/MeshCore`** (fork) only; draft PRs opened on the fork for GitHub
  Copilot review. **Never** pushed to `meshcore-dev`.
- All work stays on **Claude/Copilot**; no Codex/OpenAI delegation for this security/protocol work.

---

## 9. Risks & mitigations

| Risk | Mitigation |
| --- | --- |
| Network I/O stalls the mesh loop | Async inbound; push on core 0; snapshot-only shared state; verify forwarding during POST |
| Shared-state races (stats/neighbours) | `portMUX` snapshot; net task never touches live structures |
| Flash headroom / OTA slots | Explicit 16 MB partition table, keep dual-OTA + SPIFFS |
| HTTPS cost on S3 | `setInsecure` default on trusted LAN; TLS optional/pinned |
| Divergence from upstream `dev` | Generic/config-driven design; rebase on `dev` regularly |
| Weak 2-byte mesh MAC (pre-existing) | Out of scope to fix here; do not rely on it for the API (API uses token/TLS) |

## 10. Open questions (non-blocking; sensible defaults chosen)
- WiFi = STA only (no AP fallback) for v1. *(default: yes)*
- `POST /command` returns the raw CLI reply string (not re-parsed to JSON) in v1. *(default: yes)*
- Push cadence default 60 s. *(default: yes)*
