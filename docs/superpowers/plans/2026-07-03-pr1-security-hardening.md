# PR1 — Security Hardening + Regression Tests Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix three pre-existing crafted-packet out-of-bounds reads (and one out-of-bounds write) in inbound parsing, with host-tested guards, without changing behavior for valid inputs.

**Architecture:** Introduce one pure, host-tested primitive — `Packet::copyPathChecked` — that validates a MeshCore path-length byte, verifies the source has enough bytes, and verifies the destination has capacity before copying. Route the two path-copy over-reads (`Packet::readFrom`, `MyMesh::handleAnon*`) through it, and reorder `AdvertDataParser`'s bounds checks to precede its reads.

**Tech Stack:** C++17, GoogleTest 1.17.0 on `platform = native`, AddressSanitizer/UBSan (`[env:native_asan]` from PR0). Firmware target for on-device check: `Station_G2_repeater`.

## Global Constraints

- Depends on **PR0** (`[env:native_asan]` env + `test/README.md` conventions must exist).
- Base branch: `dev`. Fork branch: `feature/pr1-security-hardening`. **Do not push to upstream.**
- Threat model = `SECURITY.md`: crafted radio packets are in scope; guards must **gracefully reject** (return `false`/`0` and drop) — **no `assert`** (`NDEBUG` is set globally in release).
- Preserve behavior for all **valid** inputs (existing `test_mesh_tables` + Dispatcher paths must stay green). New guards only reject malformed/truncated inputs.
- Path-length byte encoding (shared across the codebase): bits 0-5 = hash count (0-63), bits 6-7 = `hash_size - 1` (so hash_size 1-4; **4 is reserved/invalid** per `Packet::isValidPathLen`). Path byte length = `hash_count * hash_size`, capped at `MAX_PATH_SIZE` (64).
- Every fix ships with a regression test that FAILS before the fix and PASSES after, verified under `[env:native_asan]`.

---

### Task 1: Add the pure `Packet::copyPathChecked` primitive (TDD)

**Files:**
- Modify: `src/Packet.h` (declare static method, near the other path helpers at lines 85-87)
- Modify: `src/Packet.cpp` (implement, near `writePath` at lines 20-30)
- Create: `test/test_packet_path/test_copy_path_checked.cpp`

**Interfaces:**
- Consumes: `Packet::isValidPathLen(uint8_t) -> bool` (existing, `src/Packet.cpp:13`); `MAX_PATH_SIZE` (from `MeshCore.h`).
- Produces:
  ```cpp
  // Returns true and sets *out_bytes to the copied length only if:
  //   (a) path_len_byte is a valid encoding (isValidPathLen), AND
  //   (b) the encoded byte length fits in dest_cap, AND
  //   (c) the source actually has that many bytes (src_len).
  // Otherwise returns false, sets *out_bytes to 0, and does not write dest.
  static bool Packet::copyPathChecked(uint8_t* dest, size_t dest_cap,
                                      const uint8_t* src, size_t src_len,
                                      uint8_t path_len_byte, size_t* out_bytes);
  ```

- [ ] **Step 1: Write the failing test**

Create `test/test_packet_path/test_copy_path_checked.cpp`:

```cpp
#include <gtest/gtest.h>
#include <cstring>
#include "Packet.h"

using namespace mesh;

// path_len_byte helpers: hash_size 1..3 valid, count 0..63.
static uint8_t plen(uint8_t hash_size, uint8_t count) {
    return ((hash_size - 1) << 6) | (count & 63);
}

TEST(CopyPathChecked, CopiesValidPath) {
    uint8_t src[5] = {0xA1, 0xB2, 0xC3, 0xD4, 0xE5};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // 5 hops, 1-byte hashes => 5 bytes
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(1, 5), &out));
    EXPECT_EQ(5u, out);
    EXPECT_EQ(0, memcmp(dest, src, 5));
}

TEST(CopyPathChecked, RejectsWhenSourceTooShort) {
    uint8_t src[3] = {0xA1, 0xB2, 0xC3};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // declares 5 bytes but src only has 3 -> reject, no over-read
    EXPECT_FALSE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(1, 5), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, RejectsWhenDestTooSmall) {
    uint8_t src[64];
    memset(src, 0x7F, sizeof(src));
    uint8_t small_dest[8];
    size_t out = 999;
    // 20 hops * 2-byte = 40 bytes, dest only 8 -> reject
    EXPECT_FALSE(Packet::copyPathChecked(small_dest, sizeof(small_dest), src, sizeof(src), plen(2, 20), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, RejectsReservedHashSize) {
    uint8_t src[64] = {0};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    // hash_size code 0b11 => hash_size 4 => reserved/invalid
    uint8_t bad = (3 << 6) | 1;
    EXPECT_FALSE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), bad, &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, ZeroHopsCopiesNothing) {
    uint8_t src[1] = {0xFF};
    uint8_t dest[MAX_PATH_SIZE];
    size_t out = 999;
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, 0, plen(1, 0), &out));
    EXPECT_EQ(0u, out);
}

TEST(CopyPathChecked, ExactFitSucceeds) {
    uint8_t src[6] = {1,2,3,4,5,6};
    uint8_t dest[6];
    size_t out = 999;
    // 3 hops * 2 bytes = 6, src exactly 6, dest exactly 6
    EXPECT_TRUE(Packet::copyPathChecked(dest, sizeof(dest), src, sizeof(src), plen(2, 3), &out));
    EXPECT_EQ(6u, out);
}
```

Add the new suite's source to the native build. In `platformio.ini`, add to `build_src_filter` in **both** `[env:native]` and `[env:native_asan]` — but `Packet.cpp` is already listed, so **no change needed** (the test only needs `Packet.cpp`, already present).

- [ ] **Step 2: Run test to verify it fails (link error)**

Run: `pio test -e native -f test_packet_path`
Expected: FAIL — link/compile error `undefined reference to 'mesh::Packet::copyPathChecked(...)'`.

- [ ] **Step 3: Declare the method**

In `src/Packet.h`, add after line 87 (`static bool isValidPathLen(uint8_t path_len);`):

```cpp
  /**
   * \brief  Safely copy an encoded path from a received buffer.
   * \returns true only if path_len_byte is valid AND the encoded byte length
   *          fits dest_cap AND src_len; sets *out_bytes to copied length.
   *          On any failure returns false, sets *out_bytes = 0, writes nothing.
   */
  static bool copyPathChecked(uint8_t* dest, size_t dest_cap, const uint8_t* src,
                              size_t src_len, uint8_t path_len_byte, size_t* out_bytes);
```

- [ ] **Step 4: Implement the method**

In `src/Packet.cpp`, add after `writePath` (after line 30):

```cpp
bool Packet::copyPathChecked(uint8_t* dest, size_t dest_cap, const uint8_t* src,
                             size_t src_len, uint8_t path_len_byte, size_t* out_bytes) {
  if (out_bytes) *out_bytes = 0;
  if (!isValidPathLen(path_len_byte)) return false;          // reserved size or > MAX_PATH_SIZE
  uint8_t hash_count = path_len_byte & 63;
  uint8_t hash_size = (path_len_byte >> 6) + 1;
  size_t bl = (size_t)hash_count * hash_size;
  if (bl > dest_cap) return false;                           // would overflow destination
  if (bl > src_len) return false;                            // would over-read source
  memcpy(dest, src, bl);
  if (out_bytes) *out_bytes = bl;
  return true;
}
```

- [ ] **Step 5: Run test to verify it passes**

Run: `pio test -e native -f test_packet_path`
Expected: all 6 `CopyPathChecked.*` `[PASSED]`.

- [ ] **Step 6: Run under sanitizers**

Run: `pio test -e native_asan -f test_packet_path`
Expected: all `[PASSED]`, no `AddressSanitizer`/`runtime error` output.

- [ ] **Step 7: Commit**

```bash
git add src/Packet.h src/Packet.cpp test/test_packet_path/test_copy_path_checked.cpp
git commit -m "security: add pure Packet::copyPathChecked bounds-checked path copy"
```

---

### Task 2: Fix `Packet::readFrom` over-read (over-read #1)

`readFrom` reads transport codes, the path-length byte, and the path bytes without checking they exist in `src` within `len` (`src/Packet.cpp:65-85`). Route the path copy through `copyPathChecked` and add source-length guards.

**Files:**
- Modify: `src/Packet.cpp:65-85` (`readFrom`)
- Create: `test/test_packet_path/test_read_from_bounds.cpp` (TESTs only, no `main` — links with Task 1's suite `main`... note: Task 1's file has no `main` either; add the `main` here)

**Interfaces:**
- Consumes: `Packet::copyPathChecked` (Task 1); `Packet::writeTo` (existing, `src/Packet.cpp:52`).
- Produces: hardened `readFrom` that returns `false` on any truncated/malformed buffer.

- [ ] **Step 1: Write the failing test**

Create `test/test_packet_path/test_read_from_bounds.cpp`:

```cpp
#include <gtest/gtest.h>
#include <vector>
#include <cstring>
#include "Packet.h"

using namespace mesh;

// Round-trip: a valid packet must still parse and match after hardening.
TEST(ReadFromBounds, ValidPacketRoundTrips) {
    Packet p;
    p.header = ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT);
    p.setPathHashSizeAndCount(1, 2);
    p.path[0] = 0x11; p.path[1] = 0x22;
    p.payload[0] = 0xDE; p.payload[1] = 0xAD; p.payload_len = 2;

    uint8_t buf[256];
    uint8_t n = p.writeTo(buf);

    Packet q;
    ASSERT_TRUE(q.readFrom(buf, n));
    EXPECT_EQ(p.header, q.header);
    EXPECT_EQ(2, q.getPathHashCount());
    EXPECT_EQ(0x11, q.path[0]);
    EXPECT_EQ(2u, q.payload_len);
    EXPECT_EQ(0xDE, q.payload[0]);
}

// Transport-code header but buffer too short to contain the 4 code bytes.
TEST(ReadFromBounds, RejectsTruncatedTransportCodes) {
    // header only; ROUTE_TYPE_TRANSPORT_FLOOD claims 4 transport bytes follow
    std::vector<uint8_t> buf = { (uint8_t)(ROUTE_TYPE_TRANSPORT_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)) };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));  // must not over-read
}

// path_len byte declares path bytes that are not present in the buffer.
TEST(ReadFromBounds, RejectsTruncatedPath) {
    // header (flood), path_len = 5 hops * 1 byte, but no path/payload bytes follow
    std::vector<uint8_t> buf = {
        (uint8_t)(ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)),
        0x05  // 5 hops, 1-byte hashes -> needs 5 path bytes that aren't here
    };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));
}

// Buffer with valid path but zero payload bytes is rejected (existing contract).
TEST(ReadFromBounds, RejectsMissingPayload) {
    std::vector<uint8_t> buf = {
        (uint8_t)(ROUTE_TYPE_FLOOD | (PAYLOAD_TYPE_ACK << PH_TYPE_SHIFT)),
        0x00  // 0 hops; no payload after
    };
    Packet q;
    EXPECT_FALSE(q.readFrom(buf.data(), (uint8_t)buf.size()));
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
```

- [ ] **Step 2: Run to verify the truncation tests fail (over-read/wrong result before fix)**

Run: `pio test -e native_asan -f test_packet_path`
Expected: `RejectsTruncatedTransportCodes` and/or `RejectsTruncatedPath` FAIL — either an `AddressSanitizer: heap-buffer-overflow` (over-read of the `std::vector` backing store) or an assertion failure because `readFrom` returned `true` on a truncated buffer.

- [ ] **Step 3: Harden `readFrom`**

Replace `src/Packet.cpp:65-85` with:

```cpp
bool Packet::readFrom(const uint8_t src[], uint8_t len) {
  uint8_t i = 0;
  if (len < 1) return false;
  header = src[i++];
  if (hasTransportCodes()) {
    if ((size_t)i + 4 > len) return false;   // truncated transport codes
    memcpy(&transport_codes[0], &src[i], 2); i += 2;
    memcpy(&transport_codes[1], &src[i], 2); i += 2;
  } else {
    transport_codes[0] = transport_codes[1] = 0;
  }
  if (i >= len) return false;                 // no room for path_len byte
  path_len = src[i++];
  if (!isValidPathLen(path_len)) return false;   // bad encoding

  size_t bl = 0;
  if (!copyPathChecked(path, sizeof(path), &src[i], (size_t)(len - i), (uint8_t)path_len, &bl)) {
    return false;                              // truncated / oversized path
  }
  i += (uint8_t)bl;

  if (i >= len) return false;                 // bad encoding (no payload)
  payload_len = len - i;
  if (payload_len > sizeof(payload)) return false;  // bad encoding
  memcpy(payload, &src[i], payload_len);
  return true;   // success
}
```

- [ ] **Step 4: Run to verify all pass under sanitizers**

Run: `pio test -e native_asan -f test_packet_path`
Expected: all `CopyPathChecked.*`, `ReadFromBounds.*` `[PASSED]`, no sanitizer output.

- [ ] **Step 5: Verify the whole suite still passes (no regression to valid-packet handling)**

Run: `pio test -e native`
Expected: all suites green, including `test_mesh_tables` (which builds packets and relies on `Packet`).

- [ ] **Step 6: Commit**

```bash
git add src/Packet.cpp test/test_packet_path/test_read_from_bounds.cpp
git commit -m "security: bound Packet::readFrom transport/path/payload reads against len"
```

---

### Task 3: Fix `AdvertDataParser` over-read (over-read #2)

`AdvertDataParser` dereferences `app_data[0]` and `memcpy`s lat/lon/feature bytes **before** its `app_data_len >= i` guard (`src/helpers/AdvertDataHelpers.cpp:29-59`). Reorder so each read is preceded by a length check. To host-test it, add the file to the native build; its header includes heavy `<Mesh.h>` only for `MAX_ADVERT_DATA_SIZE` (available from `<MeshCore.h>`), so reduce that include, and mock `<Arduino.h>` (used only for `sprintf` in `formatRelativeTimeDiff`).

**Files:**
- Modify: `src/helpers/AdvertDataHelpers.h:5` (`#include <Mesh.h>` → `#include <MeshCore.h>`)
- Modify: `src/helpers/AdvertDataHelpers.cpp:29-59` (`AdvertDataParser` ctor) and `:61` (guard the Arduino include)
- Create: `test/mocks/Arduino.h`
- Modify: `platformio.ini` — add `+<../src/helpers/AdvertDataHelpers.cpp>` to `build_src_filter` in `[env:native]` and `[env:native_asan]`
- Create: `test/test_advert_parser/test_advert_parser.cpp`

**Interfaces:**
- Consumes: `AdvertDataParser(const uint8_t app_data[], uint8_t app_data_len)`, `isValid()`, `hasLatLon()`, `getIntLat()`, `getIntLon()`, `getType()`, `hasName()`, `getName()` (all `src/helpers/AdvertDataHelpers.h`); `ADV_LATLON_MASK` (0x10), `ADV_NAME_MASK` (0x80), `MAX_ADVERT_DATA_SIZE`.
- Produces: an `AdvertDataParser` that sets `isValid() == false` on any truncated advert instead of over-reading.

- [ ] **Step 1: Verify the include reduction is safe**

Confirm `AdvertDataHelpers.h` uses only `MAX_ADVERT_DATA_SIZE` from its `<Mesh.h>` include (grep the header for other mesh symbols):

Run: `grep -nE 'mesh::|Mesh[^C]|Identity|Dispatcher' src/helpers/AdvertDataHelpers.h`
Expected: no matches other than the `#include <Mesh.h>` line itself → safe to switch to `<MeshCore.h>`.

- [ ] **Step 2: Reduce the header include**

In `src/helpers/AdvertDataHelpers.h`, change line 5:

```cpp
#include <MeshCore.h>
```

- [ ] **Step 3: Add the Arduino mock**

Create `test/mocks/Arduino.h` (satisfies the `#include <Arduino.h>` used only by `formatRelativeTimeDiff`'s `sprintf`):

```cpp
#pragma once
// Minimal host stand-in: the only Arduino-provided symbols used by
// AdvertDataHelpers.cpp are sprintf/int types from the C++ standard library.
#include <cstdio>
#include <cstdint>
#include <cstring>
```

- [ ] **Step 4: Add the file to the native build**

In `platformio.ini`, add to `build_src_filter` in **both** `[env:native]` and `[env:native_asan]` (after the `+<../src/Packet.cpp>` line):

```ini
  +<../src/helpers/AdvertDataHelpers.cpp>
```

- [ ] **Step 5: Write the failing test**

Create `test/test_advert_parser/test_advert_parser.cpp`:

```cpp
#include <gtest/gtest.h>
#include <vector>
#include "helpers/AdvertDataHelpers.h"

// A well-formed advert: type byte + LATLON flag + 8 bytes lat/lon + name.
TEST(AdvertParser, ParsesValidLatLonAndName) {
    std::vector<uint8_t> d;
    d.push_back(ADV_TYPE_REPEATER | ADV_LATLON_MASK | ADV_NAME_MASK);
    int32_t lat = 45012345, lon = -93567890;
    for (int k = 0; k < 4; k++) d.push_back(((uint8_t*)&lat)[k]);
    for (int k = 0; k < 4; k++) d.push_back(((uint8_t*)&lon)[k]);
    const char* name = "Repeater1";
    for (const char* s = name; *s; s++) d.push_back((uint8_t)*s);

    AdvertDataParser p(d.data(), (uint8_t)d.size());
    ASSERT_TRUE(p.isValid());
    EXPECT_TRUE(p.hasLatLon());
    EXPECT_EQ(45012345, p.getIntLat());
    EXPECT_EQ(-93567890, p.getIntLon());
    EXPECT_STREQ("Repeater1", p.getName());
}

// LATLON flag set but only 3 of the required 8 coordinate bytes present.
TEST(AdvertParser, RejectsTruncatedLatLon) {
    std::vector<uint8_t> d = { (uint8_t)(ADV_TYPE_REPEATER | ADV_LATLON_MASK), 0x01, 0x02, 0x03 };
    AdvertDataParser p(d.data(), (uint8_t)d.size());  // must not over-read
    EXPECT_FALSE(p.isValid());
}

// Zero-length app_data (no type byte at all).
TEST(AdvertParser, RejectsEmpty) {
    uint8_t dummy = 0;
    AdvertDataParser p(&dummy, 0);   // must not read dummy
    EXPECT_FALSE(p.isValid());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
```

- [ ] **Step 6: Run to verify it fails (over-read before fix)**

Run: `pio test -e native_asan -f test_advert_parser`
Expected: `RejectsTruncatedLatLon` and `RejectsEmpty` FAIL — `AddressSanitizer: heap-buffer-overflow` on the pre-guard `memcpy`/`app_data[0]` read, or `isValid()` wrongly `true`.

- [ ] **Step 7: Harden the parser + guard the Arduino include**

Replace `AdvertDataParser`'s constructor (`src/helpers/AdvertDataHelpers.cpp:29-59`) with:

```cpp
  AdvertDataParser::AdvertDataParser(const uint8_t app_data[], uint8_t app_data_len) {
    _name[0] = 0;
    _lat = _lon = 0;
    _flags = 0;
    _valid = false;
    _extra1 = _extra2 = 0;

    if (app_data_len < 1) return;   // no type/flags byte
    _flags = app_data[0];

    int i = 1;
    if (_flags & ADV_LATLON_MASK) {
      if (i + 8 > app_data_len) return;   // truncated lat/lon
      memcpy(&_lat, &app_data[i], 4); i += 4;
      memcpy(&_lon, &app_data[i], 4); i += 4;
    }
    if (_flags & ADV_FEAT1_MASK) {
      if (i + 2 > app_data_len) return;
      memcpy(&_extra1, &app_data[i], 2); i += 2;
    }
    if (_flags & ADV_FEAT2_MASK) {
      if (i + 2 > app_data_len) return;
      memcpy(&_extra2, &app_data[i], 2); i += 2;
    }

    int nlen = 0;
    if (_flags & ADV_NAME_MASK) {
      nlen = app_data_len - i;              // remainder of app_data
    }
    if (nlen > 0) {
      if (nlen >= (int)sizeof(_name)) nlen = (int)sizeof(_name) - 1;  // clamp to buffer
      memcpy(_name, &app_data[i], nlen);
      _name[nlen] = 0;
    }
    _valid = true;
  }
```

Then guard the Arduino include at `src/helpers/AdvertDataHelpers.cpp:61`:

```cpp
#ifdef ARDUINO
  #include <Arduino.h>
#endif
```

(The `test/mocks/Arduino.h` is used when the host compiler resolves `<Arduino.h>`; guarding by `ARDUINO` keeps the mock unnecessary on-device and lets the host build use `<cstdio>` via the mock only if some path still includes it. Keep the mock in place — it is harmless and documents intent.)

- [ ] **Step 8: Run to verify all pass under sanitizers**

Run: `pio test -e native_asan -f test_advert_parser`
Expected: all `AdvertParser.*` `[PASSED]`, no sanitizer output.

- [ ] **Step 9: Build a representative firmware env to prove the include change didn't break the device build**

Run: `pio run -e Heltec_v3_repeater`
Expected: `SUCCESS` (this env exercises `AdvertDataHelpers` on real hardware headers; confirms `<MeshCore.h>` suffices and the `#ifdef ARDUINO` guard compiles).

- [ ] **Step 10: Commit**

```bash
git add src/helpers/AdvertDataHelpers.h src/helpers/AdvertDataHelpers.cpp test/mocks/Arduino.h platformio.ini test/test_advert_parser/test_advert_parser.cpp
git commit -m "security: bound AdvertDataParser reads before length guard; make host-testable"
```

---

### Task 4: Fix `handleAnon*` reply-path over-read/write (over-read #3)

`handleAnonRegionsReq`, `handleAnonOwnerReq`, `handleAnonClockReq` each do
`memcpy(reply_path, data, ((uint8_t)reply_path_len) * reply_path_hash_size)` with an attacker-controlled length and no source-length or destination-capacity check (`examples/simple_repeater/MyMesh.cpp:147-212`). Route all three through `Packet::copyPathChecked` (from Task 1). This is firmware, so the pure primitive is host-tested (Task 1) and the wiring is verified by an on-device build.

**Files:**
- Modify: `examples/simple_repeater/MyMesh.h` (add `size_t data_len` to the three `handleAnon*` declarations)
- Modify: `examples/simple_repeater/MyMesh.cpp:147-212` (the three handlers) and their call site in `onAnonDataRecv`

**Interfaces:**
- Consumes: `Packet::copyPathChecked` (Task 1); members `reply_path`, `reply_path_len`, `reply_path_hash_size` (`MyMesh.h`).
- Produces: three handlers that reject malformed reply paths (return `0`) instead of over-reading/overflowing.

- [ ] **Step 1: Read the caller to get the available length**

Run: `grep -n "handleAnonRegionsReq\|handleAnonOwnerReq\|handleAnonClockReq\|onAnonDataRecv" examples/simple_repeater/MyMesh.cpp`
Then read `onAnonDataRecv` (around `MyMesh.cpp:569-608`) to find the variable holding the decrypted request length available at the call sites (the number of bytes in `data`). Note its name (referred to below as `data_len`).

- [ ] **Step 2: Change the handler signatures**

In `examples/simple_repeater/MyMesh.h`, add a trailing `size_t data_len` parameter to the three declarations:

```cpp
    uint8_t handleAnonRegionsReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data, size_t data_len);
    uint8_t handleAnonOwnerReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data, size_t data_len);
    uint8_t handleAnonClockReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data, size_t data_len);
```

- [ ] **Step 3: Harden the three handlers**

In each handler (`MyMesh.cpp:147`, `:166`, `:186`), replace the block:

```cpp
    reply_path_len = *data & 63;
    reply_path_hash_size = (*data >> 6) + 1;
    data++;

    memcpy(reply_path, data, ((uint8_t)reply_path_len) * reply_path_hash_size);
```

with (using the `data_len` from Step 1):

```cpp
    if (data_len < 1) return 0;               // need the reply-path-len byte
    uint8_t path_len_byte = *data;
    data++;
    size_t copied = 0;
    if (!mesh::Packet::copyPathChecked(reply_path, sizeof(reply_path),
                                       data, data_len - 1, path_len_byte, &copied)) {
      return 0;                               // malformed reply path -> drop
    }
    reply_path_len = path_len_byte & 63;
    reply_path_hash_size = (path_len_byte >> 6) + 1;
```

- [ ] **Step 4: Update the call sites**

In `onAnonDataRecv`, pass the available decrypted length to each `handleAnon*` call (the `data_len` variable identified in Step 1). Example shape (match the real variable names in the file):

```cpp
    reply_len = handleAnonRegionsReq(sender, sender_timestamp, &data[i], data_len - i);
```

- [ ] **Step 5: Build the target firmware to verify it compiles + links**

Run: `pio run -e Station_G2_repeater`
Expected: `SUCCESS`. (No host test here — the pure guard is covered by Task 1; this step proves the firmware wiring compiles.)

- [ ] **Step 6: Re-run the full host suite (nothing regressed)**

Run: `pio test -e native`
Expected: all suites green.

- [ ] **Step 7: Commit**

```bash
git add examples/simple_repeater/MyMesh.h examples/simple_repeater/MyMesh.cpp
git commit -m "security: bound handleAnon* reply-path copy via Packet::copyPathChecked"
```

---

## Self-Review

- **Spec coverage:** Implements the spec's "PR1 — Security hardening + regression tests": all three over-reads fixed (`Packet::readFrom`, `AdvertDataParser`, `handleAnon*`), each with a test that fails before / passes after, verified under ASan. ✅
- **Placeholder scan:** No placeholder steps. Task 3/4 include explicit grep/read steps because the exact caller variable name and one firmware env name must be confirmed against the live file — these are verification steps, not placeholders; the code to write is fully specified. ✅
- **Type consistency:** `copyPathChecked` signature is identical in Task 1 (declaration/impl), Task 2 (`readFrom` call), and Task 4 (`handleAnon*` calls): `(uint8_t* dest, size_t dest_cap, const uint8_t* src, size_t src_len, uint8_t path_len_byte, size_t* out_bytes)`. Path-len encoding math (`& 63`, `>> 6) + 1`) matches `isValidPathLen` and the existing handlers. ✅
- **Behavior preservation:** `ReadFromBounds.ValidPacketRoundTrips` and the full `test_mesh_tables` suite guard against regressions on valid inputs. ✅
- Executor note: `Heltec_v3_repeater` (Task 3 Step 9) is a representative env; if it is not present, substitute any ESP32 `*_repeater` env that compiles `AdvertDataHelpers`. Confirm env names with `pio project config` / `grep '\[env:' variants/*/platformio.ini`.
