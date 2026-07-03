# PR0 — Test Harness Scale-Up Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the native (host) GoogleTest harness ready for rigorous new coverage — add an AddressSanitizer/UBSan test env so out-of-bounds bugs abort tests, add coverage for currently-untested pure `Utils` functions, and document the "how to add a suite" convention.

**Architecture:** MeshCore already runs host tests via PlatformIO's `[env:native]` (GoogleTest). Each `test/<subdir>/` is one independent test binary with its own `main`; multiple `.cpp` in one subdir link into that binary. We add a sanitizer sibling env and extend coverage/docs — no restructuring.

**Tech Stack:** PlatformIO 6.1.x `platform = native`, GoogleTest 1.17.0, C++17, clang (macOS) / gcc, AddressSanitizer + UndefinedBehaviorSanitizer.

## Global Constraints

- Base branch: `dev` (upstream `meshcore-dev/MeshCore`). Work in fork `tjpaulsondev/MeshCore` on branch `feature/pr0-test-harness`. **Do not push to upstream.**
- Language: C++17. Pure modules under test must have **no** Arduino/ESP includes.
- Test command of record: `pio test -e native` (exit 0 = pass). The trailing `Python version must be between 3.10 and 3.13` message is cosmetic and does not affect the exit code.
- Do not modify firmware behavior in this PR. Tests + build config + docs only.
- Follow existing test style: `#include <gtest/gtest.h>`, `using namespace mesh;`, `TEST(Suite, Case)`, one `int main` per test binary.

---

### Task 1: Add AddressSanitizer/UBSan test env

**Files:**
- Modify: `platformio.ini` (append a new env after `[env:native]`, currently ends at line 171)

**Interfaces:**
- Consumes: existing `[env:native]` settings (`build_src_filter`, mocks include path).
- Produces: a new PlatformIO env named `native_asan` that runs the same test tree with `-fsanitize=address,undefined`. Later PRs run security tests under it.

- [ ] **Step 1: Add the sanitizer env**

Append to `platformio.ini` (after the existing `[env:native]` block that ends at line 171):

```ini
; Same host tests as [env:native], but compiled with Address+UB sanitizers so
; out-of-bounds reads/writes and UB abort the test run instead of passing silently.
[env:native_asan]
platform = native
test_framework = googletest
build_flags = -std=c++17
  -I src
  -I test/mocks
  -g -O1 -fno-omit-frame-pointer
  -fsanitize=address,undefined
  -fno-sanitize-recover=all
build_src_filter =
  -<*>
  +<../src/Utils.cpp>
  +<../src/Packet.cpp>
test_build_src = yes
lib_deps =
  google/googletest @ 1.17.0
```

- [ ] **Step 2: Verify the existing suite passes under sanitizers**

Run: `pio test -e native_asan`
Expected: `13 test cases: 13 succeeded` (the current `test_utils` + `test_mesh_tables` suites), exit code 0. No `ERROR: AddressSanitizer` / `runtime error:` lines.

- [ ] **Step 3: Verify plain env still passes (no regression)**

Run: `pio test -e native`
Expected: `13 test cases: 13 succeeded`, exit code 0.

- [ ] **Step 4: Commit**

```bash
git add platformio.ini
git commit -m "test: add native_asan env (ASan+UBSan) for host tests"
```

---

### Task 2: Cover untested pure Utils functions + document the convention

`src/Utils.cpp` has `fromHex` and `parseTextParts` that are compiled into the native build but have **no** tests. Add coverage (this also demonstrates adding a second `.cpp` to an existing suite binary), and write the convention doc.

**Files:**
- Create: `test/test_utils/test_hexparse.cpp` (TESTs only, **no** `main` — links with `test_tohex.cpp`'s `main`)
- Create: `test/README.md`

**Interfaces:**
- Consumes: `mesh::Utils::fromHex(uint8_t* dest, int dest_size, const char* src_hex) -> bool` and `mesh::Utils::parseTextParts(char* text, const char* parts[], int max_num, char separator) -> int` (defined in `src/Utils.cpp`; already in the native build).
- Produces: nothing consumed by later tasks; establishes the pattern.

- [ ] **Step 1: Write the failing tests**

Create `test/test_utils/test_hexparse.cpp`:

```cpp
#include <gtest/gtest.h>
#include <cstring>
#include "Utils.h"

using namespace mesh;

// --- Utils::fromHex: the guarantee is exact length (strlen == dest_size*2) ---

TEST(UtilsFromHex, DecodesUppercaseByte) {
    uint8_t dest[1] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 1, "AB"));
    EXPECT_EQ(0xAB, dest[0]);
}

TEST(UtilsFromHex, DecodesLowercaseByte) {
    uint8_t dest[1] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 1, "ab"));
    EXPECT_EQ(0xAB, dest[0]);
}

TEST(UtilsFromHex, DecodesMultipleBytes) {
    uint8_t dest[2] = {0};
    EXPECT_TRUE(Utils::fromHex(dest, 2, "0102"));
    EXPECT_EQ(0x01, dest[0]);
    EXPECT_EQ(0x02, dest[1]);
}

TEST(UtilsFromHex, RejectsWrongLengthTooLong) {
    uint8_t dest[1] = {0};
    EXPECT_FALSE(Utils::fromHex(dest, 1, "ABC"));  // strlen 3 != 2
}

TEST(UtilsFromHex, RejectsEmptyForNonZeroSize) {
    uint8_t dest[1] = {0};
    EXPECT_FALSE(Utils::fromHex(dest, 1, ""));  // strlen 0 != 2
}

// --- Utils::parseTextParts: in-place split on a separator ---

TEST(UtilsParseTextParts, SplitsThreeParts) {
    char text[] = "alpha,beta,gamma";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    ASSERT_EQ(3, n);
    EXPECT_STREQ("alpha", parts[0]);
    EXPECT_STREQ("beta", parts[1]);
    EXPECT_STREQ("gamma", parts[2]);
}

TEST(UtilsParseTextParts, SingleTokenNoSeparator) {
    char text[] = "solo";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    ASSERT_EQ(1, n);
    EXPECT_STREQ("solo", parts[0]);
}

TEST(UtilsParseTextParts, EmptyStringYieldsZeroParts) {
    char text[] = "";
    const char* parts[8] = {0};
    int n = Utils::parseTextParts(text, parts, 8, ',');
    EXPECT_EQ(0, n);
}
```

- [ ] **Step 2: Run tests to verify they build and pass**

These test existing, correct functions, so they should pass immediately (this task is coverage, not a fix).

Run: `pio test -e native -f test_utils`
Expected: the `UtilsToHex.*`, `UtilsFromHex.*`, and `UtilsParseTextParts.*` cases all `[PASSED]` in one `native:test_utils` binary (proves the second `.cpp` linked into the existing suite).

- [ ] **Step 3: Run under sanitizers**

Run: `pio test -e native_asan -f test_utils`
Expected: all `[PASSED]`, no sanitizer errors.

- [ ] **Step 4: Write the convention doc**

Create `test/README.md`:

```markdown
# Host (native) tests

Pure MeshCore logic is unit-tested on the host with GoogleTest via PlatformIO.

## Run

```bash
pio test -e native          # fast
pio test -e native_asan     # same tests under Address+UB sanitizers
pio test -e native -f test_utils   # one suite
```

Exit code 0 = pass. A trailing "Python version must be between 3.10 and 3.13"
message is cosmetic and does not change the exit code.

## Layout

- Each `test/<suite>/` directory compiles to one independent test binary.
- Exactly one `.cpp` per suite defines `int main(...)` (see
  `test/test_utils/test_tohex.cpp`); other `.cpp` files in the same directory
  add `TEST(...)` cases and link into that binary.
- Shared no-op stand-ins for the Arduino/crypto stack live in `test/mocks/`
  (`SHA256.h`, `AES.h`, `Stream.h`) so `src` files compile without hardware libs.

## Adding a suite

1. Create `test/test_<name>/test_<name>.cpp` with `TEST(...)` cases and an
   `int main(int argc, char** argv){ ::testing::InitGoogleTest(&argc,&argv); return RUN_ALL_TESTS(); }`.
2. If the code under test needs another `src/*.cpp`, add it to `build_src_filter`
   in **both** `[env:native]` and `[env:native_asan]` in `platformio.ini`.
3. Only add source files with no Arduino/ESP dependencies (or provide a mock in
   `test/mocks/`). Run `pio test -e native` and `pio test -e native_asan`.
```

- [ ] **Step 5: Verify the full suite is still green**

Run: `pio test -e native`
Expected: `16 test cases: 16 succeeded` (13 existing + 3 new parse tests... count = existing 13 + 5 fromHex + 3 parse = 21). Confirm the number equals prior total plus the 8 new cases and all pass.

- [ ] **Step 6: Commit**

```bash
git add test/test_utils/test_hexparse.cpp test/README.md
git commit -m "test: cover Utils::fromHex and parseTextParts; document host-test conventions"
```

---

## Self-Review

- **Spec coverage:** Implements the spec's "PR0 — Test harness scale-up" (shared/known main convention documented, `build_src_filter` extension path documented, sanitizer env added, coverage pattern set). ✅
- **Placeholder scan:** No TBD/placeholder steps; all test code and config are literal. ✅
- **Type consistency:** `fromHex`/`parseTextParts` signatures match `src/Utils.h`/`src/Utils.cpp` exactly. `native_asan` mirrors `native` `build_src_filter` (must be kept in sync when future PRs add sources — noted in `test/README.md`). ✅
- Note for executor: the exact final test-case count in Task 2 Step 5 depends on the running total; assert "prior total + 8 new, all passing" rather than a hard-coded number if it differs.
