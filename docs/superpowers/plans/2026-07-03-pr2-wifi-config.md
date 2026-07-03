# PR2 — WiFi Station + Runtime Config + Partitions Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Bring the Station G2 repeater onto WiFi (STA) with **runtime-configurable** credentials and API/ingest settings — validated, persisted in a self-versioned store, and settable over the existing CLI — plus a 16 MB partition table and a dedicated build env.

**Architecture:** A new, self-contained config subsystem under `src/helpers/net/`: pure input validators (`NetConfigValidate`), a pure serialize/deserialize codec + POD (`NetPrefs`), a thin filesystem store (`NetPrefsStore`), and an ESP-only `WiFiManager` (STA connect + reconnect, mirroring `companion_radio`). CLI keys are intercepted in the repeater's `MyMesh::handleCommand` (not shared `CommonCLI`) so WiFi config stays out of room/sensor builds. **We deliberately do NOT extend the shared `NodePrefs` blob** — it is a versionless positional format (`CommonCLI.cpp` offsets `0…294`) that would corrupt on mid-struct edits; `NetPrefs` is a separate `/net_prefs` file with its own magic+version header.

**Tech Stack:** C++17, PlatformIO, Arduino-ESP32 `WiFi.h`, GoogleTest (`native`, `native_asan`), Station G2 env.

## Global Constraints

- Depends on **PR0** (`[env:native]` + `[env:native_asan]`, `test/README.md`). Independent of PR1.
- Base branch: `dev`. Fork branch: `feature/pr2-wifi-config`. **Do not push to upstream.**
- All new code behind `-D WITH_WIFI`; the stock `Station_G2_repeater` env stays byte-for-byte unchanged. New env `Station_G2_repeater_wifi`.
- Pure modules (`NetConfigValidate`, `NetPrefs` codec) have **no** Arduino/ESP includes and are host-tested; ESP-only glue (`WiFiManager`, FS store, CLI wiring) is verified by a device build.
- WiFi is **STA only** (join an existing network). No AP. Creds are runtime, never compile-time.
- Validation rules (final): SSID 1–32 bytes no control chars; WiFi pw empty(open) or 8–63 bytes no control; token 16–64 printable non-space; ingest URL `http(s)://host[:port][/path]`, host `[A-Za-z0-9.-]`, port 1–65535, total ≤127; push interval 15–3600 s.
- Error handling: validators return `bool`; store load falls back to per-field defaults on any invalid/short/corrupt data (never crash); graceful reject with a clear CLI reply string.

## File Structure

- `src/helpers/net/NetConfigValidate.{h,cpp}` — pure validators (host-tested).
- `src/helpers/net/NetPrefs.{h,cpp}` — `NetPrefs` POD + pure `serialize`/`deserialize` codec (host-tested).
- `src/helpers/net/NetPrefsStore.{h,cpp}` — thin `FILESYSTEM` load/save wrapping the codec (ESP; guarded `#ifdef WITH_WIFI`).
- `src/helpers/esp32/WiFiManager.{h,cpp}` — STA connect + reconnect (ESP; `#ifdef WITH_WIFI`).
- `examples/simple_repeater/MyMesh.{h,cpp}` — own a `NetPrefs`, intercept `wifi.*`/`api.*`/`ingest.*`/`push.*` CLI keys, tick `WiFiManager`.
- `examples/simple_repeater/main.cpp` — bring up WiFi in `setup()`, tick in `loop()`.
- `variants/station_g2/platformio.ini` — new `[env:Station_G2_repeater_wifi]`.
- Tests: `test/test_net_config/`, `test/test_net_prefs/`.

---

### Task 1: `NetConfigValidate` pure validators (TDD)

**Files:**
- Create: `src/helpers/net/NetConfigValidate.h`, `src/helpers/net/NetConfigValidate.cpp`
- Create: `test/test_net_config/test_net_config.cpp`
- Modify: `platformio.ini` (add the new source to `[env:native]` and `[env:native_asan]` `build_src_filter`)

**Interfaces:**
- Produces:
  ```cpp
  namespace netcfg {
    bool validSsid(const char* s);
    bool validWifiPassword(const char* s);
    bool validToken(const char* s);
    bool validIngestUrl(const char* s);
    bool validPushInterval(long secs);
  }
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_net_config/test_net_config.cpp`:

```cpp
#include <gtest/gtest.h>
#include <string>
#include "helpers/net/NetConfigValidate.h"

using namespace netcfg;
static std::string rep(char c, int n){ return std::string(n, c); }

TEST(Ssid, Valid)   { EXPECT_TRUE(validSsid("MyNet")); EXPECT_TRUE(validSsid(rep('a',32).c_str())); }
TEST(Ssid, Invalid) {
  EXPECT_FALSE(validSsid(""));
  EXPECT_FALSE(validSsid(rep('a',33).c_str()));
  EXPECT_FALSE(validSsid("a\tb"));
  EXPECT_FALSE(validSsid(nullptr));
}

TEST(WifiPw, Valid)   { EXPECT_TRUE(validWifiPassword("")); EXPECT_TRUE(validWifiPassword("12345678")); EXPECT_TRUE(validWifiPassword(rep('x',63).c_str())); }
TEST(WifiPw, Invalid) {
  EXPECT_FALSE(validWifiPassword("1234567"));           // 7 < 8
  EXPECT_FALSE(validWifiPassword(rep('x',64).c_str())); // 64 > 63
  EXPECT_FALSE(validWifiPassword("pa\nss123"));
}

TEST(Token, Valid)   { EXPECT_TRUE(validToken(rep('a',16).c_str())); EXPECT_TRUE(validToken(rep('a',64).c_str())); }
TEST(Token, Invalid) {
  EXPECT_FALSE(validToken(rep('a',15).c_str()));
  EXPECT_FALSE(validToken(rep('a',65).c_str()));
  EXPECT_FALSE(validToken("tok with spaces!"));         // space
  EXPECT_FALSE(validToken(std::string(16,'\x01').c_str()));
}

TEST(Url, Valid) {
  EXPECT_TRUE(validIngestUrl("http://192.168.3.216:4567/api"));
  EXPECT_TRUE(validIngestUrl("https://potato.example.com/api/telemetry"));
  EXPECT_TRUE(validIngestUrl("https://host"));
}
TEST(Url, Invalid) {
  EXPECT_FALSE(validIngestUrl("ftp://host"));
  EXPECT_FALSE(validIngestUrl("http://"));
  EXPECT_FALSE(validIngestUrl("http://host:99999/x"));
  EXPECT_FALSE(validIngestUrl("http://host:/x"));
  EXPECT_FALSE(validIngestUrl("http://ho st/x"));
  EXPECT_FALSE(validIngestUrl(""));
  EXPECT_FALSE(validIngestUrl(("http://h/" + rep('a',200)).c_str()));
  EXPECT_FALSE(validIngestUrl("http://host:0/x"));
  EXPECT_FALSE(validIngestUrl("http://hostx bad"));     // path not starting '/'
}

TEST(Interval, Range) {
  EXPECT_TRUE(validPushInterval(15));
  EXPECT_TRUE(validPushInterval(3600));
  EXPECT_TRUE(validPushInterval(60));
  EXPECT_FALSE(validPushInterval(14));
  EXPECT_FALSE(validPushInterval(3601));
  EXPECT_FALSE(validPushInterval(0));
  EXPECT_FALSE(validPushInterval(-5));
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add to `build_src_filter` in **both** `[env:native]` and `[env:native_asan]` (after `+<../src/Packet.cpp>`):

```ini
  +<../src/helpers/net/NetConfigValidate.cpp>
```

- [ ] **Step 2: Run to verify it fails**

Run: `pio test -e native -f test_net_config`
Expected: FAIL — `fatal error: helpers/net/NetConfigValidate.h: No such file`.

- [ ] **Step 3: Create the header**

Create `src/helpers/net/NetConfigValidate.h`:

```cpp
#pragma once
#include <stddef.h>

namespace netcfg {
  bool validSsid(const char* s);
  bool validWifiPassword(const char* s);
  bool validToken(const char* s);
  bool validIngestUrl(const char* s);
  bool validPushInterval(long secs);
}
```

- [ ] **Step 4: Implement**

Create `src/helpers/net/NetConfigValidate.cpp`:

```cpp
#include "NetConfigValidate.h"
#include <string.h>

namespace netcfg {

static bool isCtrl(unsigned char c) { return c < 0x20 || c == 0x7F; }

bool validSsid(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 33);
  if (n < 1 || n > 32) return false;
  for (size_t i = 0; i < n; i++) if (isCtrl((unsigned char)s[i])) return false;
  return true;
}

bool validWifiPassword(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 64);
  if (n == 0) return true;                 // open network
  if (n < 8 || n > 63) return false;
  for (size_t i = 0; i < n; i++) if (isCtrl((unsigned char)s[i])) return false;
  return true;
}

bool validToken(const char* s) {
  if (!s) return false;
  size_t n = strnlen(s, 65);
  if (n < 16 || n > 64) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c <= 0x20 || c >= 0x7F) return false;  // printable, no space
  }
  return true;
}

bool validIngestUrl(const char* s) {
  if (!s) return false;
  size_t len = strnlen(s, 128);
  if (len == 0 || len > 127) return false;
  size_t off;
  if (strncmp(s, "https://", 8) == 0) off = 8;
  else if (strncmp(s, "http://", 7) == 0) off = 7;
  else return false;
  const char* q = s + off;
  size_t hostlen = 0;
  while (*q && *q != ':' && *q != '/') {
    char c = *q;
    bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-';
    if (!ok) return false;
    q++; hostlen++;
  }
  if (hostlen == 0) return false;
  if (*q == ':') {
    q++;
    long port = 0; size_t digits = 0;
    while (*q && *q != '/') {
      if (*q < '0' || *q > '9') return false;
      port = port * 10 + (*q - '0'); digits++;
      if (port > 65535) return false;
      q++;
    }
    if (digits == 0 || port < 1) return false;
  }
  if (*q) {
    if (*q != '/') return false;
    while (*q) { if (isCtrl((unsigned char)*q)) return false; q++; }
  }
  return true;
}

bool validPushInterval(long secs) { return secs >= 15 && secs <= 3600; }

}
```

- [ ] **Step 5: Run to verify pass (both envs)**

Run: `pio test -e native -f test_net_config` then `pio test -e native_asan -f test_net_config`
Expected: all cases `[PASSED]`, no sanitizer output.

- [ ] **Step 6: Commit**

```bash
git add src/helpers/net/NetConfigValidate.h src/helpers/net/NetConfigValidate.cpp test/test_net_config/test_net_config.cpp platformio.ini
git commit -m "feat(net): pure validators for WiFi/API/ingest config with full host tests"
```

---

### Task 2: `NetPrefs` POD + serialize/deserialize codec (TDD)

**Files:**
- Create: `src/helpers/net/NetPrefs.h`, `src/helpers/net/NetPrefs.cpp`
- Create: `test/test_net_prefs/test_net_prefs.cpp`
- Modify: `platformio.ini` (add `NetPrefs.cpp` to both native filters)

**Interfaces:**
- Consumes: `netcfg::*` validators (Task 1).
- Produces:
  ```cpp
  struct NetPrefs {
    uint8_t  wifi_enabled;      // 0/1
    char     wifi_ssid[33];
    char     wifi_pwd[64];
    char     api_token[65];
    char     ingest_url[128];
    char     ingest_token[65];
    uint16_t push_interval_secs;
    void setDefaults();         // wifi off, empty creds, push 60
  };
  // On-disk: [magic u32 0x4E455450][ver u8 1][fields, fixed order]. Returns bytes written, 0 on cap.
  size_t netPrefsSerialize(uint8_t* out, size_t cap, const NetPrefs& p);
  // Returns true only if magic+version match, length sufficient, and every field passes its
  // validator; invalid individual fields are reset to default (still returns true if magic ok).
  bool   netPrefsDeserialize(NetPrefs& out, const uint8_t* in, size_t len);
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_net_prefs/test_net_prefs.cpp`:

```cpp
#include <gtest/gtest.h>
#include <cstring>
#include "helpers/net/NetPrefs.h"

static NetPrefs sample() {
  NetPrefs p; p.setDefaults();
  p.wifi_enabled = 1;
  strcpy(p.wifi_ssid, "MSPMeshSupport");
  strcpy(p.wifi_pwd, "supersecret1");
  strcpy(p.api_token, "0123456789abcdef0123");
  strcpy(p.ingest_url, "https://potato.local/api");
  strcpy(p.ingest_token, "fedcba9876543210fedc");
  p.push_interval_secs = 120;
  return p;
}

TEST(NetPrefsCodec, RoundTrip) {
  NetPrefs a = sample();
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 0u);
  NetPrefs b; b.setDefaults();
  ASSERT_TRUE(netPrefsDeserialize(b, buf, n));
  EXPECT_EQ(1, b.wifi_enabled);
  EXPECT_STREQ("MSPMeshSupport", b.wifi_ssid);
  EXPECT_STREQ("supersecret1", b.wifi_pwd);
  EXPECT_STREQ("https://potato.local/api", b.ingest_url);
  EXPECT_EQ(120, b.push_interval_secs);
}

TEST(NetPrefsCodec, RejectsBadMagic) {
  uint8_t buf[8] = {0,0,0,0, 1, 0,0,0};
  NetPrefs b; b.setDefaults();
  EXPECT_FALSE(netPrefsDeserialize(b, buf, sizeof(buf)));
}

TEST(NetPrefsCodec, RejectsTruncated) {
  NetPrefs a = sample();
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 5u);
  NetPrefs b; b.setDefaults();
  EXPECT_FALSE(netPrefsDeserialize(b, buf, n - 1));   // one byte short
}

TEST(NetPrefsCodec, SerializeFailsOnSmallCap) {
  NetPrefs a = sample();
  uint8_t buf[4];
  EXPECT_EQ(0u, netPrefsSerialize(buf, sizeof(buf), a));
}

TEST(NetPrefsCodec, InvalidFieldResetToDefaultOnLoad) {
  NetPrefs a = sample();
  memset(a.ingest_url, 'x', sizeof(a.ingest_url));   // no null term -> invalid on load
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), a);
  ASSERT_GT(n, 0u);
  NetPrefs b; b.setDefaults();
  ASSERT_TRUE(netPrefsDeserialize(b, buf, n));       // magic ok -> true
  EXPECT_STREQ("", b.ingest_url);                    // invalid field defaulted
}

TEST(NetPrefsDefaults, SafeDefaults) {
  NetPrefs p; p.setDefaults();
  EXPECT_EQ(0, p.wifi_enabled);
  EXPECT_STREQ("", p.wifi_ssid);
  EXPECT_EQ(60, p.push_interval_secs);
}

int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }
```

Add to both native `build_src_filter`s: `+<../src/helpers/net/NetPrefs.cpp>`.

- [ ] **Step 2: Run to verify it fails**

Run: `pio test -e native -f test_net_prefs`
Expected: FAIL — missing header.

- [ ] **Step 3: Create header**

Create `src/helpers/net/NetPrefs.h`:

```cpp
#pragma once
#include <stdint.h>
#include <stddef.h>

struct NetPrefs {
  uint8_t  wifi_enabled;
  char     wifi_ssid[33];
  char     wifi_pwd[64];
  char     api_token[65];
  char     ingest_url[128];
  char     ingest_token[65];
  uint16_t push_interval_secs;

  void setDefaults();
};

size_t netPrefsSerialize(uint8_t* out, size_t cap, const NetPrefs& p);
bool   netPrefsDeserialize(NetPrefs& out, const uint8_t* in, size_t len);
```

- [ ] **Step 4: Implement**

Create `src/helpers/net/NetPrefs.cpp`:

```cpp
#include "NetPrefs.h"
#include "NetConfigValidate.h"
#include <string.h>

static const uint32_t NETPREFS_MAGIC = 0x4E455450; // 'NETP'
static const uint8_t  NETPREFS_VER   = 1;

// Fixed on-disk layout: magic(4) ver(1) wifi_enabled(1) push(2) + 5 fixed char arrays.
static const size_t BODY =
    1 /*wifi_enabled*/ + 2 /*push*/ +
    sizeof(((NetPrefs*)0)->wifi_ssid) + sizeof(((NetPrefs*)0)->wifi_pwd) +
    sizeof(((NetPrefs*)0)->api_token) + sizeof(((NetPrefs*)0)->ingest_url) +
    sizeof(((NetPrefs*)0)->ingest_token);
static const size_t TOTAL = 5 + BODY;

void NetPrefs::setDefaults() {
  wifi_enabled = 0;
  wifi_ssid[0] = 0;
  wifi_pwd[0] = 0;
  api_token[0] = 0;
  ingest_url[0] = 0;
  ingest_token[0] = 0;
  push_interval_secs = 60;
}

size_t netPrefsSerialize(uint8_t* out, size_t cap, const NetPrefs& p) {
  if (cap < TOTAL) return 0;
  uint8_t* w = out;
  memcpy(w, &NETPREFS_MAGIC, 4); w += 4;
  *w++ = NETPREFS_VER;
  *w++ = p.wifi_enabled ? 1 : 0;
  memcpy(w, &p.push_interval_secs, 2); w += 2;
  memcpy(w, p.wifi_ssid, sizeof(p.wifi_ssid)); w += sizeof(p.wifi_ssid);
  memcpy(w, p.wifi_pwd, sizeof(p.wifi_pwd)); w += sizeof(p.wifi_pwd);
  memcpy(w, p.api_token, sizeof(p.api_token)); w += sizeof(p.api_token);
  memcpy(w, p.ingest_url, sizeof(p.ingest_url)); w += sizeof(p.ingest_url);
  memcpy(w, p.ingest_token, sizeof(p.ingest_token)); w += sizeof(p.ingest_token);
  return (size_t)(w - out);
}

// Copy a fixed field ensuring null-termination, then default it if it fails its validator.
template <size_t N>
static void loadField(char (&dst)[N], const uint8_t*& r, bool (*ok)(const char*)) {
  memcpy(dst, r, N); r += N;
  dst[N - 1] = 0;                    // force termination
  if (!ok(dst)) dst[0] = 0;          // invalid -> empty default
}

bool netPrefsDeserialize(NetPrefs& out, const uint8_t* in, size_t len) {
  out.setDefaults();
  if (len < TOTAL) return false;
  uint32_t magic; memcpy(&magic, in, 4);
  if (magic != NETPREFS_MAGIC) return false;
  if (in[4] != NETPREFS_VER) return false;
  const uint8_t* r = in + 5;
  out.wifi_enabled = (*r++ ) ? 1 : 0;
  memcpy(&out.push_interval_secs, r, 2); r += 2;
  if (!netcfg::validPushInterval(out.push_interval_secs)) out.push_interval_secs = 60;
  loadField(out.wifi_ssid, r, netcfg::validSsid);
  loadField(out.wifi_pwd, r, netcfg::validWifiPassword);
  loadField(out.api_token, r, netcfg::validToken);
  loadField(out.ingest_url, r, netcfg::validIngestUrl);
  loadField(out.ingest_token, r, netcfg::validToken);
  return true;
}
```

- [ ] **Step 5: Run to verify pass (both envs)**

Run: `pio test -e native -f test_net_prefs` then `pio test -e native_asan -f test_net_prefs`
Expected: all `[PASSED]`, no sanitizer output.

- [ ] **Step 6: Commit**

```bash
git add src/helpers/net/NetPrefs.h src/helpers/net/NetPrefs.cpp test/test_net_prefs/test_net_prefs.cpp platformio.ini
git commit -m "feat(net): self-versioned NetPrefs codec with validation-on-load, host tested"
```

---

### Task 3: `NetPrefsStore` (filesystem) + `WiFiManager` (ESP glue)

Firmware-only; verified by a device build (no host test — the pure codec is already covered).

**Files:**
- Create: `src/helpers/net/NetPrefsStore.h`, `src/helpers/net/NetPrefsStore.cpp`
- Create: `src/helpers/esp32/WiFiManager.h`, `src/helpers/esp32/WiFiManager.cpp`

**Interfaces:**
- Consumes: `netPrefsSerialize`/`netPrefsDeserialize` (Task 2); `FILESYSTEM` (SPIFFS on ESP32).
- Produces:
  ```cpp
  namespace netstore {
    bool load(FILESYSTEM* fs, NetPrefs& out);   // false -> caller uses out.setDefaults()
    bool save(FILESYSTEM* fs, const NetPrefs& p);
  }
  class WiFiManager {
  public:
    void begin(const NetPrefs& prefs);   // starts STA if enabled+valid ssid
    void loop();                         // 10s reconnect backoff
    bool isConnected() const;
    const char* ip() const;              // "0.0.0.0" if down
  };
  ```

- [ ] **Step 1: Implement `NetPrefsStore`**

Create `src/helpers/net/NetPrefsStore.h`:

```cpp
#pragma once
#ifdef WITH_WIFI
#include "NetPrefs.h"
#include <helpers/CommonCLI.h>   // for FILESYSTEM typedef used across the project
namespace netstore {
  bool load(FILESYSTEM* fs, NetPrefs& out);
  bool save(FILESYSTEM* fs, const NetPrefs& p);
}
#endif
```

Create `src/helpers/net/NetPrefsStore.cpp`:

```cpp
#ifdef WITH_WIFI
#include "NetPrefsStore.h"

namespace netstore {

static const char* PATH = "/net_prefs";

bool load(FILESYSTEM* fs, NetPrefs& out) {
  out.setDefaults();
  if (!fs->exists(PATH)) return false;
#if defined(RP2040_PLATFORM)
  File f = fs->open(PATH, "r");
#else
  File f = fs->open(PATH);
#endif
  if (!f) return false;
  uint8_t buf[512];
  size_t n = f.read(buf, sizeof(buf));
  f.close();
  return netPrefsDeserialize(out, buf, n);
}

bool save(FILESYSTEM* fs, const NetPrefs& p) {
  uint8_t buf[512];
  size_t n = netPrefsSerialize(buf, sizeof(buf), p);
  if (n == 0) return false;
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(PATH);
  File f = fs->open(PATH, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File f = fs->open(PATH, "w");
#else
  File f = fs->open(PATH, "w", true);
#endif
  if (!f) return false;
  f.write(buf, n);
  f.close();
  return true;
}

}
#endif
```

- [ ] **Step 2: Implement `WiFiManager`**

Create `src/helpers/esp32/WiFiManager.h`:

```cpp
#pragma once
#ifdef WITH_WIFI
#include <helpers/net/NetPrefs.h>

class WiFiManager {
  bool _needs_reconnect = false;
  bool _started = false;
  unsigned long _last_attempt = 0;
  char _ip[16] = "0.0.0.0";
public:
  void begin(const NetPrefs& prefs);
  void loop();
  bool isConnected() const;
  const char* ip();
};
#endif
```

Create `src/helpers/esp32/WiFiManager.cpp` (mirrors `companion_radio/main.cpp:202-267`):

```cpp
#ifdef WITH_WIFI
#include "WiFiManager.h"
#include <WiFi.h>
#include <helpers/net/NetConfigValidate.h>

void WiFiManager::begin(const NetPrefs& prefs) {
  if (!prefs.wifi_enabled || !netcfg::validSsid(prefs.wifi_ssid)) return;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) _needs_reconnect = true;
    else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) _needs_reconnect = false;
  });
  WiFi.begin(prefs.wifi_ssid, prefs.wifi_pwd[0] ? prefs.wifi_pwd : nullptr);
  _started = true;
}

void WiFiManager::loop() {
  if (!_started) return;
  if (_needs_reconnect && (millis() - _last_attempt > 10000)) {
    WiFi.disconnect();
    WiFi.reconnect();
    _last_attempt = millis();
  }
}

bool WiFiManager::isConnected() const { return WiFi.status() == WL_CONNECTED; }

const char* WiFiManager::ip() {
  strncpy(_ip, WiFi.localIP().toString().c_str(), sizeof(_ip) - 1);
  _ip[sizeof(_ip) - 1] = 0;
  return _ip;
}
#endif
```

- [ ] **Step 3: Commit (builds verified in Task 5)**

```bash
git add src/helpers/net/NetPrefsStore.h src/helpers/net/NetPrefsStore.cpp src/helpers/esp32/WiFiManager.h src/helpers/esp32/WiFiManager.cpp
git commit -m "feat(net): NetPrefsStore filesystem load/save + STA WiFiManager (ESP32)"
```

---

### Task 4: Wire CLI keys + WiFi bring-up into the repeater

**Files:**
- Modify: `examples/simple_repeater/MyMesh.h` (add `#ifdef WITH_WIFI` members: `NetPrefs _net_prefs; WiFiManager _wifi;` + helper `handleNetSetGet`)
- Modify: `examples/simple_repeater/MyMesh.cpp` (`begin` loads NetPrefs + `_wifi.begin`; `handleCommand` intercepts `set/get` net keys before delegating to `_cli`; `loop` ticks `_wifi`)
- Modify: `examples/simple_repeater/main.cpp` (include guard only — WiFi is started inside `MyMesh::begin`, so main needs no change beyond confirming `the_mesh.loop()` runs)

**Interfaces:**
- Consumes: `netstore::load/save` (Task 3), `WiFiManager` (Task 3), `netcfg::*` (Task 1).
- Produces: CLI keys `set/get wifi.ssid|wifi.pwd|wifi.enabled|api.token|ingest.url|ingest.token|push.interval` on the repeater.

- [ ] **Step 1: Locate the CLI delegation point**

Run: `grep -n "handleCommand\|_cli.handleCommand\|_cli\." examples/simple_repeater/MyMesh.cpp | head`
Read the `MyMesh::handleCommand` body (around `MyMesh.cpp:1174-1263`) to confirm where local commands (`setperm`, `get acl`, `discover.neighbors`) are checked before `return _cli.handleCommand(...)`. Insert the net-key interception at that same spot.

- [ ] **Step 2: Add members + method declaration to `MyMesh.h`**

In `examples/simple_repeater/MyMesh.h`, inside the class (near other members), add:

```cpp
#ifdef WITH_WIFI
  NetPrefs _net_prefs;
  WiFiManager _wifi;
  bool handleNetSetGet(const char* command, char* reply);  // returns true if handled
#endif
```

and at the top of the header add includes:

```cpp
#ifdef WITH_WIFI
  #include <helpers/net/NetPrefs.h>
  #include <helpers/net/NetPrefsStore.h>
  #include <helpers/net/NetConfigValidate.h>
  #include <helpers/esp32/WiFiManager.h>
#endif
```

- [ ] **Step 3: Implement `handleNetSetGet` in `MyMesh.cpp`**

Add (guarded) near `handleCommand`:

```cpp
#ifdef WITH_WIFI
bool MyMesh::handleNetSetGet(const char* command, char* reply) {
  // SET
  if (memcmp(command, "set wifi.ssid ", 14) == 0) {
    const char* v = command + 14;
    if (!netcfg::validSsid(v)) { strcpy(reply, "Error: bad SSID"); return true; }
    strncpy(_net_prefs.wifi_ssid, v, sizeof(_net_prefs.wifi_ssid) - 1);
    _net_prefs.wifi_ssid[sizeof(_net_prefs.wifi_ssid) - 1] = 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK - reboot to apply"); return true;
  }
  if (memcmp(command, "set wifi.pwd ", 13) == 0) {
    const char* v = command + 13;
    if (!netcfg::validWifiPassword(v)) { strcpy(reply, "Error: bad password"); return true; }
    strncpy(_net_prefs.wifi_pwd, v, sizeof(_net_prefs.wifi_pwd) - 1);
    _net_prefs.wifi_pwd[sizeof(_net_prefs.wifi_pwd) - 1] = 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK - reboot to apply"); return true;
  }
  if (memcmp(command, "set wifi.enabled ", 17) == 0) {
    _net_prefs.wifi_enabled = (atoi(command + 17) != 0) ? 1 : 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK - reboot to apply"); return true;
  }
  if (memcmp(command, "set api.token ", 14) == 0) {
    const char* v = command + 14;
    if (!netcfg::validToken(v)) { strcpy(reply, "Error: token 16-64 printable"); return true; }
    strncpy(_net_prefs.api_token, v, sizeof(_net_prefs.api_token) - 1);
    _net_prefs.api_token[sizeof(_net_prefs.api_token) - 1] = 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK"); return true;
  }
  if (memcmp(command, "set ingest.url ", 15) == 0) {
    const char* v = command + 15;
    if (!netcfg::validIngestUrl(v)) { strcpy(reply, "Error: bad URL"); return true; }
    strncpy(_net_prefs.ingest_url, v, sizeof(_net_prefs.ingest_url) - 1);
    _net_prefs.ingest_url[sizeof(_net_prefs.ingest_url) - 1] = 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK"); return true;
  }
  if (memcmp(command, "set ingest.token ", 17) == 0) {
    const char* v = command + 17;
    if (!netcfg::validToken(v)) { strcpy(reply, "Error: token 16-64 printable"); return true; }
    strncpy(_net_prefs.ingest_token, v, sizeof(_net_prefs.ingest_token) - 1);
    _net_prefs.ingest_token[sizeof(_net_prefs.ingest_token) - 1] = 0;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK"); return true;
  }
  if (memcmp(command, "set push.interval ", 18) == 0) {
    long s = atol(command + 18);
    if (!netcfg::validPushInterval(s)) { strcpy(reply, "Error: 15-3600 secs"); return true; }
    _net_prefs.push_interval_secs = (uint16_t)s;
    netstore::save(_fs, _net_prefs); strcpy(reply, "OK"); return true;
  }
  // GET (secrets masked)
  if (memcmp(command, "get wifi.ssid", 13) == 0)  { sprintf(reply, "> %s", _net_prefs.wifi_ssid); return true; }
  if (memcmp(command, "get wifi.pwd", 12) == 0)   { sprintf(reply, "> %s", _net_prefs.wifi_pwd[0] ? "(set)" : "(empty)"); return true; }
  if (memcmp(command, "get wifi.enabled", 16) == 0){ sprintf(reply, "> %d", _net_prefs.wifi_enabled); return true; }
  if (memcmp(command, "get wifi.ip", 11) == 0)     { sprintf(reply, "> %s", _wifi.ip()); return true; }
  if (memcmp(command, "get api.token", 13) == 0)   { sprintf(reply, "> %s", _net_prefs.api_token[0] ? "(set)" : "(empty)"); return true; }
  if (memcmp(command, "get ingest.url", 14) == 0)  { sprintf(reply, "> %s", _net_prefs.ingest_url); return true; }
  if (memcmp(command, "get ingest.token", 16) == 0){ sprintf(reply, "> %s", _net_prefs.ingest_token[0] ? "(set)" : "(empty)"); return true; }
  if (memcmp(command, "get push.interval", 17) == 0){ sprintf(reply, "> %d", _net_prefs.push_interval_secs); return true; }
  return false;
}
#endif
```

Note: `_fs` — confirm the repeater keeps a `FILESYSTEM*` member; if not, store the `fs` passed to `MyMesh::begin` into a new `FILESYSTEM* _fs;` member in Step 4.

- [ ] **Step 4: Call it from `handleCommand`, load prefs + start WiFi in `begin`, tick in `loop`**

In `MyMesh::handleCommand`, immediately before `return _cli.handleCommand(...)`, add:

```cpp
#ifdef WITH_WIFI
  if (handleNetSetGet(command, reply)) return;
#endif
```

In `MyMesh::begin(FILESYSTEM* fs)`, after existing prefs load, add:

```cpp
#ifdef WITH_WIFI
  _fs = fs;                              // add `FILESYSTEM* _fs;` member if not present
  if (!netstore::load(fs, _net_prefs)) _net_prefs.setDefaults();
  _wifi.begin(_net_prefs);
#endif
```

In `MyMesh::loop()`, add near the top:

```cpp
#ifdef WITH_WIFI
  _wifi.loop();
#endif
```

- [ ] **Step 5: Add the build env**

In `variants/station_g2/platformio.ini`, add a new env after `[env:Station_G2_repeater]`:

```ini
[env:Station_G2_repeater_wifi]
extends = Station_G2
build_flags =
  ${Station_G2.build_flags}
  -D ADVERT_NAME='"Station G2 Repeater"'
  -D ADVERT_LAT=0.0
  -D ADVERT_LON=0.0
  -D ADMIN_PASSWORD='"password"'
  -D MAX_NEIGHBOURS=50
  -D WITH_WIFI=1
board_build.partitions = default_16MB.csv
board_upload.flash_size = 16MB
build_src_filter = ${Station_G2.build_src_filter}
  +<../examples/simple_repeater>
  +<helpers/esp32/WiFiManager.cpp>
  +<helpers/net/NetConfigValidate.cpp>
  +<helpers/net/NetPrefs.cpp>
  +<helpers/net/NetPrefsStore.cpp>
lib_deps =
  ${Station_G2.lib_deps}
  ${esp32_ota.lib_deps}
```

- [ ] **Step 6: Build the new env**

Run: `pio run -e Station_G2_repeater_wifi`
Expected: `SUCCESS`. Fix any compile errors (member names, `_fs`).

- [ ] **Step 7: Build the stock env to prove it is untouched**

Run: `pio run -e Station_G2_repeater`
Expected: `SUCCESS` (no `WITH_WIFI` code compiled in).

- [ ] **Step 8: Re-run host tests**

Run: `pio test -e native`
Expected: all suites green.

- [ ] **Step 9: On-device smoke (manual, note in PR)**

Flash `Station_G2_repeater_wifi`; over USB serial run `set wifi.ssid <net>`, `set wifi.pwd <pw>`, `set wifi.enabled 1`, reboot; confirm `get wifi.ip` returns a DHCP address. Record the result in the PR description.

- [ ] **Step 10: Commit**

```bash
git add examples/simple_repeater/MyMesh.h examples/simple_repeater/MyMesh.cpp examples/simple_repeater/main.cpp variants/station_g2/platformio.ini
git commit -m "feat(net): runtime WiFi/API config CLI + STA bring-up on Station G2 repeater (WITH_WIFI)"
```

---

## Self-Review

- **Spec coverage:** Implements spec "PR2 — WiFi station + runtime config + partitions": STA WiFi, runtime creds/token/URL/interval, validation, `set wifi.*` CLI, partition table, new env. Deviation (documented + better): config stored in a **separate self-versioned `NetPrefs`** file, not appended to the fragile shared `NodePrefs` blob. ✅
- **Placeholder scan:** No placeholders. Task 3/4 include grep/read verification steps for the `_fs`/`handleCommand` insertion point (verification, not placeholder — the code is fully given). ✅
- **Type consistency:** `netcfg::*` signatures identical across Tasks 1/2/4; `NetPrefs` fields identical across Tasks 2/3/4; `WiFiManager`/`netstore` signatures match declaration and use. ✅
- **Threading:** `WiFiManager::loop()` runs on the Arduino loop (core 1); no background task in this PR (the REST server + push task arrive in PR3/PR4). ✅
- Executor note: confirm `Station_G2.build_src_filter` already pulls `helpers/net/*`? It does not — the explicit `+<helpers/net/...>` lines in the env are required. Keep the `[env:native]`/`[env:native_asan]` filters in sync when adding `NetPrefs`/`NetConfigValidate`.
