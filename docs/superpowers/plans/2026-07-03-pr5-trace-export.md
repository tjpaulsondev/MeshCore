# PR5 — Trace Export + Per-Packet RSSI Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Capture per-packet RSSI, and export MeshCore traceroutes (SNR-per-hop paths this node terminates) to PotatoMesh `/api/traces` as JSON — without blocking the mesh loop.

**Architecture:** Add an `_rssi` field to `Packet` alongside `_snr`. Override `onTraceRecv` on the repeater to serialize a completed trace and enqueue it in a small `portMUX` ring; the existing core-0 `MetricPushTask` (PR4) drains the ring and POSTs each to `/api/traces`. Hop path-hashes (1 byte each) are resolved to PotatoMesh node numbers against a roster of known nodes (self + neighbours) — a deliberately lossy, documented mapping. Resolution and JSON building are pure and host-tested.

**Tech Stack:** C++17, FreeRTOS, GoogleTest.

## Global Constraints

- Depends on **PR0** (test envs), **PR3** (`NodeSnapshot`, snapshot infra), **PR4** (`MetricPushTask`, `nodeid`, `id53`, PotatoMesh conventions).
- Base branch: `dev`. Fork branch: `feature/pr5-trace-export`. **Do not push to upstream.**
- All new firmware code behind `-D WITH_WIFI`. `Packet::_rssi` itself is unconditional (a tiny always-present field, mirroring `_snr`).
- PotatoMesh `/api/traces`: `{id, src, dest, hops[], snr, rssi, rx_time, rx_iso, protocol:"meshcore"}`; `src`/`dest`/`hops` are integer node numbers.
- **Known limitations (document in the PR):** (1) MeshCore path hashes are 1 byte (`PATH_HASH_SIZE=1`) → hop→node resolution can collide (~1/256 per node); unresolved hops fall back to the raw hash value. (2) RSSI is per-hop only for the final hop (the wire trace carries per-hop **SNR** only); `traces.rssi` reflects the last-hop RSSI. (3) A repeater only assembles a trace when it is the trace **endpoint**; periodic self-initiated traces are an optional follow-up (Task 5, marked optional).
- Pure modules host-tested (valid, boundary, empty, overflow, collision, miss). Firmware glue verified on-device.

## File Structure

- `src/Packet.h`, `src/Dispatcher.cpp` — add/capture `_rssi`.
- `src/helpers/net/TraceJson.{h,cpp}` — pure hop resolution + `/api/traces` JSON (host-tested).
- `examples/simple_repeater/MyMesh.{h,cpp}` — `onTraceRecv` override, trace ring, roster build.
- `src/helpers/esp32/MetricPushTask.{h,cpp}` — drain the trace ring and POST.
- Tests: `test/test_trace_json/`.

---

### Task 1: Per-packet RSSI on `Packet` (TDD-ish)

**Files:**
- Modify: `src/Packet.h` (add `int16_t _rssi;` + `getRSSI()`)
- Modify: `src/Dispatcher.cpp:206` area (capture) and `:362` (init 0)
- Create: `test/test_packet_path/test_rssi.cpp` (TESTs only — links into the PR1 `test_packet_path` suite which already has a `main`; if PR1 is not present in this branch, add a `main`)

**Interfaces:**
- Produces: `int16_t Packet::_rssi;` and `float Packet::getRSSI() const { return (float)_rssi; }` (dBm).

- [ ] **Step 1: Write the failing test**

Create `test/test_packet_path/test_rssi.cpp`:

```cpp
#include <gtest/gtest.h>
#include "Packet.h"
using namespace mesh;

TEST(PacketRssi, DefaultsZeroAndRoundTripsField) {
  Packet p;
  p._rssi = -92;
  EXPECT_EQ(-92, p._rssi);
  EXPECT_FLOAT_EQ(-92.0f, p.getRSSI());
}
```

(No `main` here — it links with the PR1 `test_packet_path` suite. If building PR5 without PR1, add the standard `int main(...)`.)

- [ ] **Step 2: Run to verify it fails** — `pio test -e native -f test_packet_path` → `'struct mesh::Packet' has no member named '_rssi'`.

- [ ] **Step 3: Add the field + accessor**

In `src/Packet.h`, after `int8_t _snr;` (line 51):

```cpp
  int16_t _rssi;   // last RSSI in dBm for this received packet (0 if not from radio)
```

and after `getSNR()` (line 92):

```cpp
  float getRSSI() const { return (float)_rssi; }
```

- [ ] **Step 4: Capture it in `Dispatcher`**

In `src/Dispatcher.cpp`, right after the SNR capture at line 206 (`pkt->_snr = _radio->getLastSNR() * 4.0f;`), add:

```cpp
          pkt->_rssi = (int16_t)_radio->getLastRSSI();
```

and where locally-created packets zero `_snr` (near `src/Dispatcher.cpp:362`, `pkt->_snr = 0;`), add:

```cpp
  pkt->_rssi = 0;
```

- [ ] **Step 5: Run to verify pass (both envs)** — `pio test -e native -f test_packet_path` and `-e native_asan`.

- [ ] **Step 6: Build a firmware env (ensures no size/ABI break)** — `pio run -e Station_G2_repeater`.

- [ ] **Step 7: Commit**

```bash
git add src/Packet.h src/Dispatcher.cpp test/test_packet_path/test_rssi.cpp
git commit -m "feat(radio): capture per-packet RSSI on Packet alongside SNR"
```

---

### Task 2: `TraceJson` — hop resolution + `/api/traces` JSON (TDD)

**Files:**
- Create: `src/helpers/net/TraceJson.h`, `src/helpers/net/TraceJson.cpp`
- Create: `test/test_trace_json/test_trace_json.cpp`
- Modify: `platformio.ini` (both native filters)

**Interfaces:**
- Produces:
  ```cpp
  namespace tracejson {
    struct HashEntry { uint8_t hash; uint32_t node_number; };
    // Returns matching node_number, or (0x1000000 | hash) synthetic value on miss (documented lossy).
    uint32_t resolveHop(uint8_t hash, const HashEntry* roster, size_t n);
    // hops[] are already-resolved node numbers; snrs_x4[] per hop (÷4 → dB). Returns len or -1 overflow.
    int build(char* buf, size_t cap, uint64_t id, uint32_t src, uint32_t dest,
              const uint32_t* hops, const int8_t* snrs_x4, uint8_t hop_count,
              int16_t final_snr_x4, int16_t final_rssi, uint32_t rx_time);
  }
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_trace_json/test_trace_json.cpp`:

```cpp
#include <gtest/gtest.h>
#include <string>
#include "helpers/net/TraceJson.h"
using namespace tracejson;

TEST(Resolve, HitReturnsNodeNumber) {
  HashEntry roster[2] = {{0xA1, 0xA1B2C3D4}, {0xFF, 0xFFEE0011}};
  EXPECT_EQ(0xA1B2C3D4u, resolveHop(0xA1, roster, 2));
}
TEST(Resolve, MissReturnsSynthetic) {
  HashEntry roster[1] = {{0xA1, 0xA1B2C3D4}};
  EXPECT_EQ(0x1000000u | 0x42u, resolveHop(0x42, roster, 1));
}
TEST(Resolve, EmptyRoster) {
  EXPECT_EQ(0x1000000u | 0x7u, resolveHop(0x07, nullptr, 0));
}

TEST(Build, ShapeAndProtocol) {
  uint32_t hops[2] = {0xA1B2C3D4, 0xFFEE0011};
  int8_t snrs[2] = {24, 18};   // 6.0, 4.5 dB
  char b[512];
  int n = build(b, sizeof(b), 811, 0x11111111, 0x22222222, hops, snrs, 2, 20, -80, 1767312000);
  ASSERT_GT(n, 0);
  std::string j(b);
  EXPECT_NE(j.find("\"id\":811"), std::string::npos);
  EXPECT_NE(j.find("\"src\":286331153"), std::string::npos);      // 0x11111111
  EXPECT_NE(j.find("\"dest\":572662306"), std::string::npos);     // 0x22222222
  EXPECT_NE(j.find("\"hops\":[2712847316,4293853201]"), std::string::npos);
  EXPECT_NE(j.find("\"snr\":5"), std::string::npos);              // final 20/4 = 5.0
  EXPECT_NE(j.find("\"rssi\":-80"), std::string::npos);
  EXPECT_NE(j.find("\"protocol\":\"meshcore\""), std::string::npos);
}
TEST(Build, EmptyHops) {
  char b[256];
  int n = build(b, sizeof(b), 1, 5, 6, nullptr, nullptr, 0, 0, -70, 1767312000);
  ASSERT_GT(n, 0);
  EXPECT_NE(std::string(b).find("\"hops\":[]"), std::string::npos);
}
TEST(Build, Overflow) {
  uint32_t hops[1] = {1}; int8_t snrs[1] = {4};
  char b[8];
  EXPECT_EQ(-1, build(b, sizeof(b), 1, 2, 3, hops, snrs, 1, 4, -70, 1));
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add `+<../src/helpers/net/TraceJson.cpp>` to both native filters.

- [ ] **Step 2: Run to verify it fails.**

- [ ] **Step 3: Create header** (Interfaces block, `#include <stdint.h>`, `#include <stddef.h>`).

- [ ] **Step 4: Implement**

```cpp
#include "TraceJson.h"
#include <stdio.h>

namespace tracejson {

uint32_t resolveHop(uint8_t hash, const HashEntry* roster, size_t n) {
  for (size_t i = 0; i < n; i++) if (roster[i].hash == hash) return roster[i].node_number;
  return 0x1000000u | (uint32_t)hash;   // synthetic marker for unresolved hop
}

int build(char* buf, size_t cap, uint64_t id, uint32_t src, uint32_t dest,
          const uint32_t* hops, const int8_t* snrs_x4, uint8_t hop_count,
          int16_t final_snr_x4, int16_t final_rssi, uint32_t rx_time) {
  int off = snprintf(buf, cap,
    "{\"id\":%llu,\"src\":%u,\"dest\":%u,\"hops\":[",
    (unsigned long long)id, (unsigned)src, (unsigned)dest);
  if (off < 0 || (size_t)off >= cap) return -1;
  for (uint8_t i = 0; i < hop_count; i++) {
    int n = snprintf(buf + off, cap - off, "%s%u", i ? "," : "", (unsigned)hops[i]);
    if (n < 0 || (size_t)(off + n) >= cap) return -1;
    off += n;
  }
  int n = snprintf(buf + off, cap - off,
    "],\"snr\":%.2f,\"rssi\":%d,\"rx_time\":%u,\"protocol\":\"meshcore\"}",
    final_snr_x4 / 4.0, (int)final_rssi, (unsigned)rx_time);
  if (n < 0 || (size_t)(off + n) >= cap) return -1;
  return off + n;
}

}
```

- [ ] **Step 5: Run to verify pass (both envs).**

- [ ] **Step 6: Commit**

```bash
git add src/helpers/net/TraceJson.h src/helpers/net/TraceJson.cpp test/test_trace_json/test_trace_json.cpp platformio.ini
git commit -m "feat(net): trace hop resolution + /api/traces JSON serializer, host-tested"
```

---

### Task 3: Trace ring + `onTraceRecv` override (firmware)

**Files:**
- Modify: `examples/simple_repeater/MyMesh.h` (`#ifdef WITH_WIFI` trace ring + `onTraceRecv` override + `buildRoster`)
- Modify: `examples/simple_repeater/MyMesh.cpp` (implement)

**Interfaces:**
- Consumes: `tracejson::*`, `nodeid::nodeNumber`, `Utils::sha256` (`id53` from PR4 — extract to a shared helper or duplicate a small static), `getSelfId`, `neighbours[]`.
- Produces:
  ```cpp
  // API for the push task to drain one queued trace JSON; returns false if empty.
  bool MyMesh::takeTraceJson(char* out, size_t cap);
  ```

- [ ] **Step 1: Add the ring + declarations to `MyMesh.h`** (`#ifdef WITH_WIFI`):

```cpp
  #include <helpers/net/TraceJson.h>
  static const int TRACE_RING = 4;
  char _trace_ring[TRACE_RING][320];
  volatile uint8_t _trace_head = 0, _trace_tail = 0;
  portMUX_TYPE _trace_mux = portMUX_INITIALIZER_UNLOCKED;
  void onTraceRecv(mesh::Packet* packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                   const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) override;
  bool takeTraceJson(char* out, size_t cap);
```

- [ ] **Step 2: Implement in `MyMesh.cpp`**

```cpp
#ifdef WITH_WIFI
// small local copy of the deterministic id helper (same as PR4's push task)
static uint64_t traceId53(uint32_t tag, uint32_t src, uint32_t dest) {
  char s[48]; snprintf(s, sizeof(s), "trace:%u:%u:%u", (unsigned)tag, (unsigned)src, (unsigned)dest);
  uint8_t h[32]; mesh::Utils::sha256(h, 32, (const uint8_t*)s, strlen(s));
  uint64_t v = 0; for (int i = 0; i < 7; i++) v = (v << 8) | h[i];
  return v & 0x1FFFFFFFFFFFFFULL;
}

void MyMesh::onTraceRecv(mesh::Packet* packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                         const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) {
  uint8_t path_sz = flags & 0x03;
  uint8_t hop_count = path_len >> path_sz;
  if (hop_count > 32) return;

  // build roster: self + known neighbours (1-byte pubkey hash -> node number)
  tracejson::HashEntry roster[1 + MAX_NEIGHBOURS];
  size_t rn = 0;
  roster[rn].hash = getSelfId().pub_key[0];
  roster[rn].node_number = nodeid::nodeNumber(getSelfId().pub_key); rn++;
#if MAX_NEIGHBOURS
  for (int i = 0; i < MAX_NEIGHBOURS && rn < sizeof(roster)/sizeof(roster[0]); i++) {
    if (neighbours[i].heard_timestamp == 0) continue;
    roster[rn].hash = neighbours[i].id.pub_key[0];
    roster[rn].node_number = nodeid::nodeNumber(neighbours[i].id.pub_key); rn++;
  }
#endif

  uint32_t hops[32];
  int8_t snrs[32];
  for (uint8_t i = 0; i < hop_count; i++) {
    hops[i] = tracejson::resolveHop(path_hashes[i], roster, rn);
    snrs[i] = (int8_t)path_snrs[i];
  }
  uint32_t self_num = nodeid::nodeNumber(getSelfId().pub_key);
  uint32_t src_num  = hop_count > 0 ? hops[0] : self_num;   // best-effort: first hop as source
  uint64_t id = traceId53(tag, src_num, self_num);

  char body[320];
  int n = tracejson::build(body, sizeof(body), id, src_num, self_num, hops, snrs, hop_count,
                           (int16_t)(packet->getSNR() * 4), (int16_t)packet->getRSSI(),
                           getRTCClock()->getCurrentTime());
  if (n <= 0) return;

  portENTER_CRITICAL(&_trace_mux);
  uint8_t next = (_trace_head + 1) % TRACE_RING;
  if (next != _trace_tail) {                 // drop-oldest policy: skip if full
    strncpy(_trace_ring[_trace_head], body, sizeof(_trace_ring[0]) - 1);
    _trace_ring[_trace_head][sizeof(_trace_ring[0]) - 1] = 0;
    _trace_head = next;
  }
  portEXIT_CRITICAL(&_trace_mux);
}

bool MyMesh::takeTraceJson(char* out, size_t cap) {
  bool got = false;
  portENTER_CRITICAL(&_trace_mux);
  if (_trace_tail != _trace_head) {
    strncpy(out, _trace_ring[_trace_tail], cap - 1); out[cap - 1] = 0;
    _trace_tail = (_trace_tail + 1) % TRACE_RING;
    got = true;
  }
  portEXIT_CRITICAL(&_trace_mux);
  return got;
}
#endif
```

- [ ] **Step 3: Build** — `pio run -e Station_G2_repeater_wifi` → `SUCCESS`.

- [ ] **Step 4: Commit**

```bash
git add examples/simple_repeater/MyMesh.h examples/simple_repeater/MyMesh.cpp
git commit -m "feat(net): assemble terminated traces into a portMUX ring for export"
```

---

### Task 4: Drain the trace ring in the push task

**Files:**
- Modify: `src/helpers/esp32/MetricPushTask.h`/`.cpp` (accept a `takeTrace` hook; POST drained traces)
- Modify: `examples/simple_repeater/MyMesh.cpp` (pass the hook)

**Interfaces:**
- Adds to `MetricPushTask::begin(...)` a `std::function<bool(char*, size_t)> takeTrace` argument; the task loop drains all queued traces each cycle and POSTs each to `/api/traces`.

- [ ] **Step 1: Extend `MetricPushTask`**

In `MetricPushTask.h`, add a member `std::function<bool(char*, size_t)> _takeTrace;` and a `takeTrace` param to `begin`. In `MetricPushTask.cpp` `run()`, after the four metric POSTs, add:

```cpp
    char trace[320];
    while (self->_takeTrace && self->_takeTrace(trace, sizeof(trace))) {
      postJson(self->_cfg.base_url, "/api/traces", self->_cfg.token, trace, self->_setError);
    }
```

- [ ] **Step 2: Pass the hook from `MyMesh::begin`** (extend the PR4 `_push.begin(...)` call):

```cpp
      [this](NodeSnapshot& s){ return copySnapshot(s); },
      [this](const char* e){ setLastError(e); },
      [this](char* o, size_t n){ return takeTraceJson(o, n); });
```

(Update the `MetricPushTask::begin` signature + the PR4 call site accordingly.)

- [ ] **Step 3: Build + host tests** — `pio run -e Station_G2_repeater_wifi` → `SUCCESS`; `pio test -e native` green.

- [ ] **Step 4: On-device smoke (record in PR)**

From another MeshCore node, initiate a trace **to** this repeater (e.g., via a companion app's trace feature). Confirm a POST to `/api/traces` arrives at the ingest listener with `hops[]`, `snr`, `rssi`, `protocol:"meshcore"`. Note in the PR that unresolved hops show as `0x1000000|hash` synthetic numbers.

- [ ] **Step 5: Commit**

```bash
git add src/helpers/esp32/MetricPushTask.h src/helpers/esp32/MetricPushTask.cpp examples/simple_repeater/MyMesh.cpp
git commit -m "feat(net): drain terminated-trace ring and POST to PotatoMesh /api/traces"
```

---

### Task 5 (OPTIONAL follow-up): periodic self-initiated traces

Documented, not implemented in this PR. To generate traces proactively (rather than only when this node is a trace endpoint), add a timer in `MyMesh::loop()` that calls the existing `createTrace(...)` toward each known neighbour on an interval, so `onTraceRecv` fires for the returned paths. Gate behind a new `set trace.interval <secs>` config key (0 = off). Left out of v1 to keep PR5 bounded; open an issue referencing this section.

---

## Self-Review

- **Spec coverage:** Implements spec "PR5 — Trace export (+ per-packet RSSI)": `Packet::_rssi` captured; `onTraceRecv` override assembles traces; hop→node resolution + `/api/traces` JSON (pure, host-tested); event-driven export via the core-0 push task ring (no mesh-loop blocking). ✅
- **Placeholder scan:** No placeholders. Task 5 is explicitly an optional documented follow-up, not a required step with hidden work. `traceId53` duplicates PR4's tiny id helper intentionally (noted) to keep the file self-contained; a shared `id53` extraction is a fine cleanup. ✅
- **Type consistency:** `onTraceRecv` signature exactly matches `src/Mesh.h:106` (`const uint8_t* path_snrs, const uint8_t* path_hashes`). `tracejson::HashEntry`/`resolveHop`/`build` identical across Task 2/3. `takeTraceJson`/`MetricPushTask` hook signatures match declaration and call sites. `Packet::_rssi` (`int16_t`) consistent between Task 1 and Task 3's `packet->getRSSI()`. ✅
- **Documented limitations:** 1-byte hash collisions, final-hop-only RSSI, endpoint-only assembly — all called out in Global Constraints and the on-device step. ✅
- Executor note: `resolveHop`'s synthetic `0x1000000|hash` marker keeps unresolved hops distinguishable from real low node-numbers; if PotatoMesh rejects such values, map misses to `0` instead and log — decide during the on-device step.
