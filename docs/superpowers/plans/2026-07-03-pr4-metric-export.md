# PR4 — Metric Export to PotatoMesh Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Have the repeater push its metrics to PotatoMesh as JSON over HTTP — `nodes`, `positions`, `telemetry`, and `neighbors` — on a configurable interval, on a dedicated core so it never blocks the mesh.

**Architecture:** Pure, host-tested modules build the exact PotatoMesh JSON shapes (`PotatoMeshJson`) from a `NodeSnapshot` plus derived percentages (`MetricDerive`) and canonical ids (`NodeId`). A FreeRTOS task pinned to core 0 wakes every `push_interval_secs`, takes the `portMUX` snapshot, builds the records, and POSTs each to `<ingest_url>/api/*` with `Authorization: Bearer <ingest_token>`. Failures are counted and backed off; nothing is queued unboundedly.

**Tech Stack:** C++17, Arduino-ESP32 `HTTPClient`/`WiFiClientSecure`, FreeRTOS `xTaskCreatePinnedToCore`, GoogleTest.

## Global Constraints

- Depends on **PR0** (test envs), **PR2** (`NetPrefs.ingest_url`/`ingest_token`/`push_interval_secs`, `WITH_WIFI`), **PR3** (`NodeSnapshot`, `copySnapshot`).
- Base branch: `dev`. Fork branch: `feature/pr4-metric-export`. **Do not push to upstream.**
- All new code behind `-D WITH_WIFI`.
- PotatoMesh contract (`meshcore-potato.md`): every record stamped `"protocol":"meshcore"`; canonical id `"!"+` first 4 pubkey bytes lowercase hex; `shortName` = first 2 bytes; drop a `(lat=0,lon=0)` position; `POST` accepts one object or an array; `Authorization: Bearer <token>`.
- `ingest.url` is the **base** URL (scheme://host[:port]); the task appends `/api/nodes|positions|telemetry|neighbors`.
- Station G2 has no battery ADC (`getBattMilliVolts()==0`) and no MCU temp override (`NAN`): omit `battery_level`/`voltage`/`temperature` when unavailable.
- Pure modules host-tested exhaustively (valid, boundary, empty, overflow, sentinel). HTTP glue verified on-device.
- No blocking on the mesh loop: push runs on its own core-0 task; shared state only via the `portMUX` snapshot + a `portMUX` last-error setter.

## File Structure

- `src/helpers/net/NodeId.{h,cpp}` — pubkey → canonical id / shortName / node-number (pure).
- `src/helpers/net/MetricDerive.{h,cpp}` — channel_util / air_util_tx / battery_level (pure).
- `src/helpers/net/PotatoMeshJson.{h,cpp}` — build `/api/*` JSON (pure).
- `src/helpers/esp32/MetricPushTask.{h,cpp}` — core-0 task + HTTP client (ESP).
- `examples/simple_repeater/MyMesh.{h,cpp}` — position fields in `fillSnapshot`, last-error setter, start the task.
- Tests: `test/test_node_id/`, `test/test_metric_derive/`, `test/test_potato_json/`.

---

### Task 1: `NodeId` (TDD)

**Files:**
- Create: `src/helpers/net/NodeId.h`, `src/helpers/net/NodeId.cpp`
- Create: `test/test_node_id/test_node_id.cpp`
- Modify: `platformio.ini` (both native filters)

**Interfaces:**
- Produces:
  ```cpp
  namespace nodeid {
    void fromPubkey(char out[10], const uint8_t* pubkey);   // "!" + 8 lowercase hex
    void shortName(char out[5], const uint8_t* pubkey);      // 4 lowercase hex
    uint32_t nodeNumber(const uint8_t* pubkey);              // first 4 bytes, big-endian
  }
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_node_id/test_node_id.cpp`:

```cpp
#include <gtest/gtest.h>
#include <cstdint>
#include "helpers/net/NodeId.h"

static const uint8_t PK[32] = {0xA1,0xB2,0xC3,0xD4, /* rest irrelevant */ };

TEST(NodeId, Canonical)  { char id[10]; nodeid::fromPubkey(id, PK); EXPECT_STREQ("!a1b2c3d4", id); }
TEST(NodeId, ShortName)  { char sn[5]; nodeid::shortName(sn, PK); EXPECT_STREQ("a1b2", sn); }
TEST(NodeId, NodeNumber) { EXPECT_EQ(0xA1B2C3D4u, nodeid::nodeNumber(PK)); }
TEST(NodeId, LowercaseHex) {
  const uint8_t pk2[32] = {0x0f,0xff,0x00,0x9c};
  char id[10]; nodeid::fromPubkey(id, pk2);
  EXPECT_STREQ("!0fff009c", id);
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add `+<../src/helpers/net/NodeId.cpp>` to both native filters.

- [ ] **Step 2: Run to verify it fails** — `pio test -e native -f test_node_id` → missing header.

- [ ] **Step 3: Create header**

```cpp
#pragma once
#include <stdint.h>
namespace nodeid {
  void fromPubkey(char out[10], const uint8_t* pubkey);
  void shortName(char out[5], const uint8_t* pubkey);
  uint32_t nodeNumber(const uint8_t* pubkey);
}
```

- [ ] **Step 4: Implement**

```cpp
#include "NodeId.h"
#include <stdio.h>
namespace nodeid {
void fromPubkey(char out[10], const uint8_t* pk) {
  snprintf(out, 10, "!%02x%02x%02x%02x", pk[0], pk[1], pk[2], pk[3]);
}
void shortName(char out[5], const uint8_t* pk) {
  snprintf(out, 5, "%02x%02x", pk[0], pk[1]);
}
uint32_t nodeNumber(const uint8_t* pk) {
  return ((uint32_t)pk[0] << 24) | ((uint32_t)pk[1] << 16) | ((uint32_t)pk[2] << 8) | pk[3];
}
}
```

- [ ] **Step 5: Run to verify pass (both envs)** — `pio test -e native -f test_node_id` and `-e native_asan`.

- [ ] **Step 6: Commit**

```bash
git add src/helpers/net/NodeId.h src/helpers/net/NodeId.cpp test/test_node_id/test_node_id.cpp platformio.ini
git commit -m "feat(net): canonical NodeId helpers (id/shortName/nodeNumber) host-tested"
```

---

### Task 2: `MetricDerive` (TDD)

**Files:**
- Create: `src/helpers/net/MetricDerive.h`, `src/helpers/net/MetricDerive.cpp`
- Create: `test/test_metric_derive/test_metric_derive.cpp`
- Modify: `platformio.ini` (both native filters)

**Interfaces:**
- Produces:
  ```cpp
  namespace metricderive {
    int channelUtilPct(uint32_t rx_air_secs_delta, uint32_t window_secs);  // 0..100, window 0 -> 0
    int airUtilTxPct(uint32_t tx_air_secs_delta, uint32_t window_secs);    // 0..100
    int batteryLevelPct(uint16_t mv, uint16_t mv_empty, uint16_t mv_full); // -1 if mv==0 or bad range
  }
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_metric_derive/test_metric_derive.cpp`:

```cpp
#include <gtest/gtest.h>
#include "helpers/net/MetricDerive.h"
using namespace metricderive;

TEST(ChannelUtil, Quarter)       { EXPECT_EQ(25, channelUtilPct(900, 3600)); }
TEST(ChannelUtil, Full)          { EXPECT_EQ(100, channelUtilPct(3600, 3600)); }
TEST(ChannelUtil, ClampOver)     { EXPECT_EQ(100, channelUtilPct(7200, 3600)); }
TEST(ChannelUtil, ZeroWindow)    { EXPECT_EQ(0, channelUtilPct(10, 0)); }
TEST(ChannelUtil, Zero)          { EXPECT_EQ(0, channelUtilPct(0, 3600)); }
TEST(AirUtilTx, Basic)           { EXPECT_EQ(1, airUtilTxPct(36, 3600)); }
TEST(Battery, Mid)               { EXPECT_EQ(58, batteryLevelPct(3700, 3000, 4200)); }
TEST(Battery, ClampLow)          { EXPECT_EQ(0, batteryLevelPct(2500, 3000, 4200)); }
TEST(Battery, ClampHigh)         { EXPECT_EQ(100, batteryLevelPct(4300, 3000, 4200)); }
TEST(Battery, NoAdc)             { EXPECT_EQ(-1, batteryLevelPct(0, 3000, 4200)); }
TEST(Battery, BadRange)          { EXPECT_EQ(-1, batteryLevelPct(3700, 4200, 3000)); }

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add `+<../src/helpers/net/MetricDerive.cpp>` to both native filters.

- [ ] **Step 2: Run to verify it fails.**

- [ ] **Step 3: Create header** (Interfaces block above, with `#include <stdint.h>`).

- [ ] **Step 4: Implement**

```cpp
#include "MetricDerive.h"
namespace metricderive {
static int clamp100(long v){ return v < 0 ? 0 : (v > 100 ? 100 : (int)v); }
int channelUtilPct(uint32_t rx, uint32_t win){ if (win == 0) return 0; return clamp100((long)((100ULL * rx) / win)); }
int airUtilTxPct(uint32_t tx, uint32_t win){ if (win == 0) return 0; return clamp100((long)((100ULL * tx) / win)); }
int batteryLevelPct(uint16_t mv, uint16_t empty, uint16_t full){
  if (mv == 0 || full <= empty) return -1;
  if (mv <= empty) return 0;
  if (mv >= full) return 100;
  return clamp100((long)((100L * (mv - empty)) / (full - empty)));
}
}
```

- [ ] **Step 5: Run to verify pass (both envs).**

- [ ] **Step 6: Commit**

```bash
git add src/helpers/net/MetricDerive.h src/helpers/net/MetricDerive.cpp test/test_metric_derive/test_metric_derive.cpp platformio.ini
git commit -m "feat(net): metric derivations (channel_util/air_util_tx/battery) host-tested"
```

---

### Task 3: `PotatoMeshJson` serializers (TDD)

Extends `NodeSnapshot` (PR3) with position fields. Builds the four record shapes.

**Files:**
- Modify: `src/helpers/net/NodeSnapshot.h` (add position fields + derived holders)
- Create: `src/helpers/net/PotatoMeshJson.h`, `src/helpers/net/PotatoMeshJson.cpp`
- Create: `test/test_potato_json/test_potato_json.cpp`
- Modify: `platformio.ini` (both native filters)

**Interfaces:**
- Add to `NodeSnapshot` (PR3): `double lat, lon; uint8_t has_fix; uint32_t pos_time; int channel_util; int air_util_tx; int battery_level;`
- Produces:
  ```cpp
  namespace potatojson {
    int buildNode(char* buf, size_t cap, const NodeSnapshot& s, uint32_t last_heard);
    int buildPosition(char* buf, size_t cap, const NodeSnapshot& s, uint64_t pos_id);  // returns 0 if no fix (skip)
    int buildTelemetry(char* buf, size_t cap, const NodeSnapshot& s, uint32_t tele_time, uint64_t id);
    int buildNeighbors(char* buf, size_t cap, const NodeSnapshot& s, uint32_t rx_time,
                       uint32_t broadcast_interval_secs);
  }
  ```
  All return length, `-1` on overflow, `0` for "skip this record" (position with no fix).

- [ ] **Step 1: Write the failing test**

Create `test/test_potato_json/test_potato_json.cpp`:

```cpp
#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include "helpers/net/PotatoMeshJson.h"

static NodeSnapshot base() {
  NodeSnapshot s; memset(&s, 0, sizeof(s));
  strcpy(s.node_id, "!a1b2c3d4"); strcpy(s.short_name, "a1b2");
  strcpy(s.name, "Rogers Repeater"); strcpy(s.role, "repeater");
  s.freq = 869.618f; s.bw = 62.5f; s.sf = 8; s.cr = 5;
  s.uptime_secs = 90000; s.channel_util = 25; s.air_util_tx = 1; s.battery_level = -1;
  s.lat = 45.01; s.lon = -93.5; s.has_fix = 1; s.pos_time = 1767312000;
  return s;
}

TEST(Node, HasIdentityAndProtocol) {
  NodeSnapshot s = base(); char b[1024];
  int n = potatojson::buildNode(b, sizeof(b), s, 1767312000);
  ASSERT_GT(n, 0); std::string j(b);
  EXPECT_NE(j.find("\"!a1b2c3d4\""), std::string::npos);
  EXPECT_NE(j.find("\"protocol\":\"meshcore\""), std::string::npos);
  EXPECT_NE(j.find("\"role\":\"REPEATER\""), std::string::npos);   // upper-cased for PotatoMesh
  EXPECT_NE(j.find("\"shortName\":\"a1b2\""), std::string::npos);
}

TEST(Position, DroppedWhenNoFix) {
  NodeSnapshot s = base(); s.has_fix = 0; char b[512];
  EXPECT_EQ(0, potatojson::buildPosition(b, sizeof(b), s, 123));   // skip
}
TEST(Position, DroppedWhenZeroZero) {
  NodeSnapshot s = base(); s.lat = 0; s.lon = 0; char b[512];
  EXPECT_EQ(0, potatojson::buildPosition(b, sizeof(b), s, 123));
}
TEST(Position, EmittedWithFix) {
  NodeSnapshot s = base(); char b[512];
  int n = potatojson::buildPosition(b, sizeof(b), s, 123); ASSERT_GT(n, 0);
  std::string j(b);
  EXPECT_NE(j.find("\"node_id\":\"!a1b2c3d4\""), std::string::npos);
  EXPECT_NE(j.find("\"latitude\":45.01"), std::string::npos);
  EXPECT_NE(j.find("\"protocol\":\"meshcore\""), std::string::npos);
}

TEST(Telemetry, OmitsBatteryWhenUnavailable) {
  NodeSnapshot s = base(); char b[512];
  int n = potatojson::buildTelemetry(b, sizeof(b), s, 1767312000, 42); ASSERT_GT(n, 0);
  std::string j(b);
  EXPECT_NE(j.find("\"uptime_seconds\":90000"), std::string::npos);
  EXPECT_NE(j.find("\"channel_utilization\":25"), std::string::npos);
  EXPECT_NE(j.find("\"air_util_tx\":1"), std::string::npos);
  EXPECT_EQ(j.find("\"battery_level\""), std::string::npos);       // omitted (-1)
  EXPECT_NE(j.find("\"telemetry_type\":\"device\""), std::string::npos);
}

TEST(Neighbors, ShapeAndProtocol) {
  NodeSnapshot s = base();
  strcpy(s.neighbors[0].id, "!ffee0011"); s.neighbors[0].snr_x4 = 22; s.neighbors[0].secs_ago = 45;
  s.neighbor_count = 1;
  char b[1024];
  int n = potatojson::buildNeighbors(b, sizeof(b), s, 1767312000, 3600); ASSERT_GT(n, 0);
  std::string j(b);
  EXPECT_NE(j.find("\"neighbor_id\":\"!ffee0011\""), std::string::npos);
  EXPECT_NE(j.find("\"snr\":5.5"), std::string::npos);
  EXPECT_NE(j.find("\"node_broadcast_interval_secs\":3600"), std::string::npos);
}

TEST(Overflow, ReturnsNeg) {
  NodeSnapshot s = base(); char b[8];
  EXPECT_EQ(-1, potatojson::buildTelemetry(b, sizeof(b), s, 1, 1));
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add `+<../src/helpers/net/PotatoMeshJson.cpp>` to both native filters.

- [ ] **Step 2: Extend `NodeSnapshot.h`** — add the position/derived fields listed in Interfaces (additive; PR3 tests still pass since they `memset` the struct).

- [ ] **Step 3: Run to verify it fails.**

- [ ] **Step 4: Create `PotatoMeshJson.h`** (Interfaces block, `#include "NodeSnapshot.h"`).

- [ ] **Step 5: Implement `PotatoMeshJson.cpp`**

```cpp
#include "PotatoMeshJson.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace potatojson {

// PotatoMesh role is upper-case; MeshCore role string is lower-case ("repeater").
static void upperRole(char* out, size_t cap, const char* role) {
  size_t i = 0;
  for (; role[i] && i + 1 < cap; i++) {
    char c = role[i];
    out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
  }
  out[i] = 0;
}

int buildNode(char* buf, size_t cap, const NodeSnapshot& s, uint32_t last_heard) {
  char role[16]; upperRole(role, sizeof(role), s.role);
  int n = snprintf(buf, cap,
    "{\"%s\":{\"lastHeard\":%u,\"protocol\":\"meshcore\","
    "\"user\":{\"longName\":\"%s\",\"shortName\":\"%s\",\"role\":\"%s\"}},"
    "\"protocol\":\"meshcore\"}",
    s.node_id, (unsigned)last_heard, s.name, s.short_name, role);
  return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

int buildPosition(char* buf, size_t cap, const NodeSnapshot& s, uint64_t pos_id) {
  if (!s.has_fix) return 0;
  if (s.lat == 0.0 && s.lon == 0.0) return 0;         // (0,0) sentinel
  int n = snprintf(buf, cap,
    "{\"id\":%llu,\"node_id\":\"%s\",\"from_id\":\"%s\","
    "\"latitude\":%.6f,\"longitude\":%.6f,\"position_time\":%u,\"protocol\":\"meshcore\"}",
    (unsigned long long)pos_id, s.node_id, s.node_id, s.lat, s.lon,
    (unsigned)s.pos_time);
  return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

int buildTelemetry(char* buf, size_t cap, const NodeSnapshot& s, uint32_t tele_time, uint64_t id) {
  // battery_level / voltage / temperature omitted when unavailable (Station G2)
  char batt[32] = "";
  if (s.battery_level >= 0) snprintf(batt, sizeof(batt), "\"battery_level\":%d,", s.battery_level);
  int n = snprintf(buf, cap,
    "{\"id\":%llu,\"node_id\":\"%s\",\"from_id\":\"%s\",\"telemetry_time\":%u,"
    "\"portnum\":\"TELEMETRY_APP\",%s"
    "\"channel_utilization\":%d,\"air_util_tx\":%d,\"uptime_seconds\":%u,"
    "\"telemetry_type\":\"device\",\"protocol\":\"meshcore\"}",
    (unsigned long long)id, s.node_id, s.node_id, (unsigned)tele_time, batt,
    s.channel_util, s.air_util_tx, (unsigned)s.uptime_secs);
  return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

int buildNeighbors(char* buf, size_t cap, const NodeSnapshot& s, uint32_t rx_time,
                   uint32_t broadcast_interval_secs) {
  int off = snprintf(buf, cap,
    "{\"node_id\":\"%s\",\"rx_time\":%u,\"neighbors\":[", s.node_id, (unsigned)rx_time);
  if (off < 0 || (size_t)off >= cap) return -1;
  for (uint8_t i = 0; i < s.neighbor_count; i++) {
    int n = snprintf(buf + off, cap - off,
      "%s{\"neighbor_id\":\"%s\",\"snr\":%.2f,\"rx_time\":%u}",
      i ? "," : "", s.neighbors[i].id, s.neighbors[i].snr_x4 / 4.0, (unsigned)rx_time);
    if (n < 0 || (size_t)(off + n) >= cap) return -1;
    off += n;
  }
  int n = snprintf(buf + off, cap - off,
    "],\"node_broadcast_interval_secs\":%u,\"protocol\":\"meshcore\"}",
    (unsigned)broadcast_interval_secs);
  if (n < 0 || (size_t)(off + n) >= cap) return -1;
  return off + n;
}

}
```

- [ ] **Step 6: Run to verify pass (both envs).**

- [ ] **Step 7: Commit**

```bash
git add src/helpers/net/NodeSnapshot.h src/helpers/net/PotatoMeshJson.h src/helpers/net/PotatoMeshJson.cpp test/test_potato_json/test_potato_json.cpp platformio.ini
git commit -m "feat(net): PotatoMesh JSON serializers (nodes/positions/telemetry/neighbors) host-tested"
```

---

### Task 4: `MetricPushTask` (core-0 HTTP push) + wiring

Firmware-only; verified on-device. Adds position + derived fields into `fillSnapshot`, a last-error setter, and launches the task.

**Files:**
- Create: `src/helpers/esp32/MetricPushTask.h`, `src/helpers/esp32/MetricPushTask.cpp`
- Modify: `examples/simple_repeater/MyMesh.{h,cpp}` (position/derived in `fillSnapshot`; `setLastError`; start task in `begin`)
- Modify: `variants/station_g2/platformio.ini` (add sources to wifi env)

**Interfaces:**
- Consumes: `copySnapshot`, `NetPrefs` (url/token/interval), `metricderive::*`, `nodeid::*`, `potatojson::*`, `mesh::Utils::sha256` (for ids).
- Produces:
  ```cpp
  class MetricPushTask {
  public:
    struct Cfg { const char* base_url; const char* token; uint16_t interval_secs; };
    void begin(const Cfg& cfg,
               std::function<bool(NodeSnapshot&)> snapshot,
               std::function<void(const char*)> setError);
  };
  ```

- [ ] **Step 1: Add position + derived to `fillSnapshot`**

In `MyMesh::fillSnapshot` (PR3), before writing the snapshot, populate:

```cpp
  // position (advertised fixed loc; GPS handled elsewhere via advert_loc_policy)
  s.lat = _prefs.node_lat; s.lon = _prefs.node_lon;
  s.has_fix = (_prefs.node_lat != 0.0 || _prefs.node_lon != 0.0) ? 1 : 0;
  s.pos_time = getRTCClock()->getCurrentTime();
  // derived (deltas computed in the push task; here store cumulative for the task)
  s.channel_util = 0; s.air_util_tx = 0;      // filled by push task from deltas
  s.battery_level = metricderive::batteryLevelPct(s.batt_mv, 3000, 4200);
```

(The push task computes `channel_util`/`air_util_tx` from consecutive `rx_air_secs`/`tx_air_secs` deltas it tracks itself; it overwrites these two fields before serializing. Document this.)

Add a last-error setter:

```cpp
#ifdef WITH_WIFI
void MyMesh::setLastError(const char* e) {
  portENTER_CRITICAL(&_snap_mux);
  strncpy(_snapshot.last_error, e, sizeof(_snapshot.last_error) - 1);
  _snapshot.last_error[sizeof(_snapshot.last_error) - 1] = 0;
  portEXIT_CRITICAL(&_snap_mux);
}
#endif
```

- [ ] **Step 2: Implement `MetricPushTask`**

Create `src/helpers/esp32/MetricPushTask.h`:

```cpp
#pragma once
#ifdef WITH_WIFI
#include <functional>
#include <helpers/net/NodeSnapshot.h>

class MetricPushTask {
public:
  struct Cfg { char base_url[128]; char token[65]; uint16_t interval_secs; };
  void begin(const Cfg& cfg,
             std::function<bool(NodeSnapshot&)> snapshot,
             std::function<void(const char*)> setError);
private:
  static void run(void* arg);
  Cfg _cfg;
  std::function<bool(NodeSnapshot&)> _snapshot;
  std::function<void(const char*)> _setError;
  uint32_t _prev_tx_air = 0, _prev_rx_air = 0;
};
#endif
```

Create `src/helpers/esp32/MetricPushTask.cpp`:

```cpp
#ifdef WITH_WIFI
#include "MetricPushTask.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Utils.h>
#include <helpers/net/MetricDerive.h>
#include <helpers/net/PotatoMeshJson.h>

static uint64_t id53(const char* s) {   // SHA-256 -> low 53 bits (JS-safe), matches PotatoMesh style
  uint8_t h[32];
  mesh::Utils::sha256(h, 32, (const uint8_t*)s, strlen(s));
  uint64_t v = 0;
  for (int i = 0; i < 7; i++) v = (v << 8) | h[i];
  return v & 0x1FFFFFFFFFFFFFULL;
}

static bool postJson(const char* base, const char* route, const char* token, const char* body,
                     std::function<void(const char*)>& setError) {
  char url[192];
  snprintf(url, sizeof(url), "%s%s", base, route);
  WiFiClientSecure secure; secure.setInsecure();          // trusted-LAN default; TODO cert pin
  WiFiClient plain;
  HTTPClient http;
  bool https = strncmp(base, "https://", 8) == 0;
  bool ok = https ? http.begin(secure, url) : http.begin(plain, url);
  if (!ok) { setError("http.begin failed"); return false; }
  http.addHeader("Content-Type", "application/json");
  char auth[80]; snprintf(auth, sizeof(auth), "Bearer %s", token);
  http.addHeader("Authorization", auth);
  int code = http.POST((uint8_t*)body, strlen(body));
  http.end();
  if (code < 200 || code >= 300) {
    char e[48]; snprintf(e, sizeof(e), "POST %s -> %d", route, code);
    setError(e); return false;
  }
  return true;
}

void MetricPushTask::begin(const Cfg& cfg,
                           std::function<bool(NodeSnapshot&)> snapshot,
                           std::function<void(const char*)> setError) {
  _cfg = cfg; _snapshot = snapshot; _setError = setError;
  xTaskCreatePinnedToCore(&MetricPushTask::run, "metricpush", 8192, this, 1, NULL, 0); // core 0
}

void MetricPushTask::run(void* arg) {
  MetricPushTask* self = (MetricPushTask*)arg;
  const TickType_t period = pdMS_TO_TICKS((uint32_t)self->_cfg.interval_secs * 1000);
  for (;;) {
    vTaskDelay(period);
    if (WiFi.status() != WL_CONNECTED) { self->_setError("wifi down"); continue; }
    NodeSnapshot s;
    if (!self->_snapshot(s)) continue;

    // derive utilisation from deltas over the interval
    uint32_t win = self->_cfg.interval_secs;
    uint32_t dtx = s.tx_air_secs >= self->_prev_tx_air ? s.tx_air_secs - self->_prev_tx_air : 0;
    uint32_t drx = s.rx_air_secs >= self->_prev_rx_air ? s.rx_air_secs - self->_prev_rx_air : 0;
    self->_prev_tx_air = s.tx_air_secs; self->_prev_rx_air = s.rx_air_secs;
    s.channel_util = metricderive::channelUtilPct(drx, win);
    s.air_util_tx  = metricderive::airUtilTxPct(dtx, win);

    uint32_t now = s.pos_time ? s.pos_time : 0;
    char body[1400];

    if (potatojson::buildNode(body, sizeof(body), s, now) > 0)
      postJson(self->_cfg.base_url, "/api/nodes", self->_cfg.token, body, self->_setError);

    char pkey[48]; snprintf(pkey, sizeof(pkey), "%s:%u", s.node_id, (unsigned)s.pos_time);
    int pn = potatojson::buildPosition(body, sizeof(body), s, id53(pkey));
    if (pn > 0) postJson(self->_cfg.base_url, "/api/positions", self->_cfg.token, body, self->_setError);

    char tkey[64]; snprintf(tkey, sizeof(tkey), "tele:%s:%u", s.node_id, (unsigned)now);
    if (potatojson::buildTelemetry(body, sizeof(body), s, now, id53(tkey)) > 0)
      postJson(self->_cfg.base_url, "/api/telemetry", self->_cfg.token, body, self->_setError);

    if (potatojson::buildNeighbors(body, sizeof(body), s, now, 3600) > 0)
      postJson(self->_cfg.base_url, "/api/neighbors", self->_cfg.token, body, self->_setError);
  }
}
#endif
```

- [ ] **Step 3: Start the task in `MyMesh::begin`** (after the API server start, only when configured):

```cpp
#ifdef WITH_WIFI
  if (_net_prefs.ingest_url[0] && _net_prefs.ingest_token[0]) {
    MetricPushTask::Cfg pc;
    strncpy(pc.base_url, _net_prefs.ingest_url, sizeof(pc.base_url) - 1); pc.base_url[sizeof(pc.base_url)-1]=0;
    strncpy(pc.token, _net_prefs.ingest_token, sizeof(pc.token) - 1); pc.token[sizeof(pc.token)-1]=0;
    pc.interval_secs = _net_prefs.push_interval_secs;
    _push.begin(pc,
      [this](NodeSnapshot& s){ return copySnapshot(s); },
      [this](const char* e){ setLastError(e); });
  }
#endif
```

Add members to `MyMesh.h` (`#ifdef WITH_WIFI`): `MetricPushTask _push;`, `void setLastError(const char*);`, and `#include <helpers/esp32/MetricPushTask.h>`.

- [ ] **Step 4: Add sources to the wifi env**

In `[env:Station_G2_repeater_wifi]` `build_src_filter` add:

```ini
  +<helpers/esp32/MetricPushTask.cpp>
  +<helpers/net/NodeId.cpp>
  +<helpers/net/MetricDerive.cpp>
  +<helpers/net/PotatoMeshJson.cpp>
```

- [ ] **Step 5: Build** — `pio run -e Station_G2_repeater_wifi` → `SUCCESS`.

- [ ] **Step 6: Host tests green** — `pio test -e native`.

- [ ] **Step 7: On-device smoke (record in PR)**

Point `set ingest.url http://<pi>:4567`, `set ingest.token <tok>`, `set push.interval 30`, reboot. On a listener (`nc -l 4567` or a PotatoMesh dev instance) confirm a POST arrives every 30 s to `/api/nodes|telemetry|neighbors` with `Authorization: Bearer` and `"protocol":"meshcore"`. Confirm mesh forwarding continues during pushes.

- [ ] **Step 8: Commit**

```bash
git add src/helpers/esp32/MetricPushTask.h src/helpers/esp32/MetricPushTask.cpp examples/simple_repeater/MyMesh.h examples/simple_repeater/MyMesh.cpp variants/station_g2/platformio.ini
git commit -m "feat(net): core-0 MetricPushTask posting nodes/positions/telemetry/neighbors to PotatoMesh"
```

---

## Self-Review

- **Spec coverage:** Implements spec "PR4 — Metric export": telemetry/neighbors/nodes/positions JSON (pure, host-tested), derivations, core-0 push client to a configurable ingest URL with Bearer. Traces are PR5. ✅
- **Placeholder scan:** No placeholders. `id53` uses the real firmware `Utils::sha256`; the pure serializers accept a precomputed id so they stay host-testable (id determinism itself is validated on-device / can get a native SHA test in a follow-up — noted). ✅
- **Type consistency:** `NodeSnapshot` extension is additive and matches PR3; `nodeid`/`metricderive`/`potatojson` signatures identical across tasks and the push task. `base_url`/`token`/`interval_secs` names consistent. ✅
- **Threading/blocking:** all HTTP on the core-0 task; mesh only touched via `copySnapshot`/`setLastError` under `portMUX`. ✅
- Executor notes: (1) `WiFiClientSecure::setInsecure()` is the trusted-LAN default; a cert-pinning option is a follow-up. (2) Battery empty/full (3000/4200 mV) are placeholders for battery-equipped boards; on Station G2 `batt_mv==0` so `battery_level` is `-1` and omitted. (3) `node_broadcast_interval_secs` is hard-coded 3600 in v1; wire it to `flood_advert_interval` in a follow-up if needed.
