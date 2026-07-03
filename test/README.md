# Host (native) tests

Pure MeshCore logic is unit-tested on the host with GoogleTest via PlatformIO.

## Run

```bash
pio test -e native            # fast (~5s); use this locally
pio test -e native -f test_utils   # one suite
pio test -e native_asan       # same tests under Address+UB sanitizers (Linux/CI)
```

Exit code 0 = pass. A trailing "Python version must be between 3.10 and 3.13"
message is cosmetic and does not change the exit code.

### `native_asan` and macOS

`native_asan` compiles the suite with `-fsanitize=address,undefined` so
out-of-bounds reads/writes abort the run instead of passing silently. It runs
cleanly on Linux (and in CI), but **AddressSanitizer binaries can hang at startup
on recent Apple clang / macOS toolchains** — if `pio test -e native_asan` stalls
at "Testing...", that is the toolchain, not the tests. Use `pio test -e native`
locally on macOS; rely on `native_asan` in Linux CI for the sanitizer pass.

Security tests are written so their core guarantee is also checked behaviorally
under plain `native` (e.g. a bounds primitive returns `false` for a too-short
buffer), so the sanitizer is a bonus OOB catch, not the sole proof.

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
   `test/mocks/`). Run `pio test -e native`.
