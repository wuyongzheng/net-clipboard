# Building and testing

Both makefiles use Python 3.7+ (standard library only) to generate the build
version. GNU make runs `python3` and NMAKE runs `python`. Git is needed for
local version detection and the version tests in `make check`.

## Windows client

The Windows client builds with either toolchain, from the same sources:

| Toolchain | Where | Build file | Output |
|---|---|---|---|
| MinGW-w64 + GNU make | Linux (cross-compile), or Windows in an MSYS2 MINGW64 shell | `Makefile` | `build/` |
| Microsoft C++ Build Tools (MSVC) + NMAKE | Windows | `Makefile.msvc` | `build\msvc\` |

Both produce a self-contained `net-clipboard.exe`: the C/C++ runtime is linked
statically (`-static` / `/MT`) and only Windows system DLLs are used. Both compile the pinned
[zstd C source](../third_party/zstd/README.md) directly. No library download
or external DLL is needed. The executable embeds the license notices. The server is Go (standard library only) and builds
anywhere Go runs; it is built with `CGO_ENABLED=0` as a static binary.

Keep the code compilable with both: no GCC- or MSVC-only extensions outside
`#if` guards (see `NC_PRINTF` in `client/windows/log.h`).

## Linux CLI

Build with `make cli`. This target requires GNU make, a C++17 compiler with
filesystem support, pkg-config, and development packages providing
`libcurl`, `libcrypto` (OpenSSL) and `libzstd`. To check prerequisites:

```sh
pkg-config --modversion libcurl libcrypto libzstd
make cli
build/net-clipboard --help
```

Use your distribution's development packages. For example, the library
packages on Debian-based systems are `libcurl4-openssl-dev libssl-dev
libzstd-dev`. On RPM-based systems they are commonly `libcurl-devel
openssl-devel libzstd-devel`. The build fails if a dependency is unavailable.
It never installs packages or falls back to the bundled Windows source.
Override `CXX_LINUX` or `PKG_CONFIG` as needed. Go, Wine and the Windows
toolchains are unnecessary for `make cli` and `make check-cli`.

Prebuilt clients use glibc, libstdc++, libgcc, libcurl.so.4, libcrypto.so.3
and libzstd.so.1. Compatibility depends on the architecture and shared
library ABIs. Build locally on systems with different ABIs or older runtimes.
Use `readelf -d build/net-clipboard` to inspect dependencies.

### Linux sanitizer checks

Run `make check-sanitize` with a compiler and runtimes supporting
AddressSanitizer and UndefinedBehaviorSanitizer. This runs the shared and
Linux unit tests, followed by the CLI end-to-end tests against a local Go
server and Python test server. It requires the usual CLI development
packages, Go and Python 3. No Wine or Windows compiler is needed.

The target builds a separate CLI in `build/sanitize/` with debug symbols
and frame pointers. A sanitizer finding fails the tests. Normal builds
and release artifacts use their usual flags and paths.

## MinGW-w64 (GNU make)

Requirements:

| Tool | Used for |
|---|---|
| `x86_64-w64-mingw32-g++`, `x86_64-w64-mingw32-windres` (mingw-w64) | Windows client |
| Go 1.24 or newer (`go` in `PATH`, or `/usr/local/go/bin/go`) | server |
| wine (64-bit), Linux only | running client tests |
| python3 (standard library) | `make e2e` (imitates an intercepting proxy) and regenerating icons |

```
make            Windows client, native Linux CLI and Go server
make client     build/net-clipboard.exe
make cli        build/net-clipboard
make server     build/net-clipboard-server
make tests      build/tests.exe
make check-cli  native Linux and common unit tests
make check      both clients' unit tests plus version check and Go vet/test
make e2e-cli    Linux round trips against a local server and proxy simulator
make e2e        also run Windows and cross-platform round trips under Wine
make check-sanitize   Linux unit and end-to-end tests with ASan and UBSan
make dist       local release files and checksums in build/dist/
make clean
```

The end-to-end tests use Python 3, the Go server on loopback port 18080
and an intercept simulator on 18081. Override `E2E_PORT` and
`E2E_INTERCEPT_PORT` if needed. Logs are under `build/`.

On Linux, wine uses its own prefix in `build/wineprefix` (created on first
use), so `~/.wine` is not touched. Override `WINEPREFIX` or `E2E_PORT` if
needed.

On Windows with MSYS2 (`pacman -S make mingw-w64-x86_64-gcc`), run in the
MINGW64 shell and use the native tool names, e.g.
`make client tests CXX=g++ WINDRES=windres`, then run `build/tests.exe`
directly.

## Microsoft C++ Build Tools (NMAKE)

Requirements: "Desktop development with C++" from Visual Studio 2019 or
later, or the standalone Build Tools, with a Windows 10/11 SDK. Go is
optional; it is only needed for the server targets.

Open an **x64 Native Tools Command Prompt for VS** in the repository root:

```
nmake /f Makefile.msvc                build\msvc\net-clipboard.exe
nmake /f Makefile.msvc tests          build\msvc\tests.exe
nmake /f Makefile.msvc check-client   run the client unit tests
nmake /f Makefile.msvc check          client unit tests + go vet/test (needs Go)
nmake /f Makefile.msvc e2e            round trip against a local Windows build of the server (needs Go)
nmake /f Makefile.msvc server         cross-compile the Linux server (needs Go)
nmake /f Makefile.msvc clean
```

NMAKE has no automatic header dependency tracking, so every object depends on
every header. A header change rebuilds the whole client, which takes a few
seconds.

## What the tests cover

- `tools/test_version.py` uses a temporary repository to check tags,
  development builds, dirty files, release overrides and invalid tags.
- `server/server_test.go` and `offload_test.go` cover FIFO eviction, replacement,
  expiry, info framing, storage limits, HTTP responses, size suffixes, first-fit
  allocation, disk failures and concurrent reads and replacements.
- `client/tests/test_common.h` and `test_linux.cpp` cover Unicode, path
  validation, wire lengths, text conversion, compression, crypto and role locks.
  Linux, MinGW and MSVC read the same fixed encrypted and compressed
  fixtures. The tests check stored bytes, metadata, format selection
  and rejection of truncated clips.
- `client/tests/e2e.py` uses isolated XDG directories and real client processes.
  It checks all three modes, type selection, directory merges, permissions,
  symlinks, overwrite policy, metadata sizes, script output, binary streams,
  proxy handling, a reverse proxy stripping `/netclip/`, short downloads,
  failed writes to `/dev/full`, disk offloading and transfers of Chinese
  filenames and text between Linux and the Windows test program. In Both
  mode it checks reading back a sent clip and re-sending a staged file.
- `client/tests/test_windows.cpp` (under wine):
  - hex encoding
  - PBKDF2 and HMAC known-answer vectors
  - key derivation
  - AES-GCM round trip, plus rejection of tampering, wrong keys and the
    wrong ID
  - payload round trip and rejection of malformed payloads
  - mode selection, legacy INI shortcuts, hotkey parsing and conflicts
  - URL building
  - DPAPI
  - DIB to PNG to DIB round trip
  - the paster upload guard
  - proxy address parsing
  - log redaction of clip IDs and authentication tokens
- `make e2e`: a real WinINet PUT and GET through the server, directly and via a
  manual proxy, plus detection of an intercepting proxy (302 to an HTML page).
  The NMAKE `e2e` target skips the interception check.

## What needs a real Windows PC

The tray UI, settings dialog, hotkeys, the clipboard itself, simulated Ctrl+V,
the corporate proxy (PAC, NTLM on and off) and HTTPS through a TLS-inspecting proxy are not
covered by automated tests. After changing them, check them by hand:

1. Copier: copy text from a browser, send it, and check the notification and
   log.
2. Paster: fetch and paste into Notepad (text), Word (HTML/RTF) and Paint
   (image).
3. Paster: open the tray menu and use *Fetch and paste*. It should paste into
   the window that was active before.
4. Paster: confirm the menu has no *Send* item.
5. Check that first setup has no selected mode and requires a choice.
   Reopen Settings after a restart and verify that the choice is locked.
6. In Both mode, check the purple arrows, all three transfer actions and
   both hotkeys. Fetch a file and send it back. Verify it still pastes.
7. Swap the hotkeys. Check that Settings rejects duplicate shortcuts and
   Ctrl+V in Both mode. If another app owns one shortcut, the other should
   still work. Check the legacy `hotkey` with a Copier or Paster INI.
8. Open *Clipboard info* in all three modes. Verify the dialog scrolls and
   previously staged files can still be pasted after it closes.
9. Download a large clip and check the tray tooltip percentage.

## Icons

`client/windows/res/*.ico` (normal and busy variants) are generated and committed. After
changing `tools/make_icons.py`, run `python3 tools/make_icons.py`.

## Versioning and releases

The owner chooses the release version by tagging the commit. The Windows
client, both Linux clients and both servers use the same version. The
[protocol components](protocol.md) each have their own version and only
change when that component becomes incompatible.

1. Check that the intended changes are committed and the tests pass.
2. Tag and push the release. For example, to release 0.7.0 run
   `git tag v0.7.0 && git push origin master v0.7.0`.
3. The release workflow passes the triggering tag to each build through
   `NC_RELEASE_TAG`. The build validates the `vX.Y.Z` format. Each component
   is a decimal number from 0 to 65535 without leading zeros, as the
   Windows version resource uses 16-bit fields.
4. GitHub Actions builds and tests the Linux clients on native runners,
   packages them with the Windows client and Linux servers, and checks
   the versions. The draft includes all five binaries, licenses, checksums
   and generated notes.
5. Review the draft on GitHub and publish it manually.

### Local versions

`make version` prints the software version. `tools/version.py` uses
`git describe --tags --dirty` for local builds. At a release tag such as
`v0.7.0` the version is `0.7.0`. Three commits later it might be
`0.7.0-3-gabcdef1`. Changes to tracked files append `-dirty`. With no
reachable release tag the fallback is `dev-g<hash>`, or `dev` when Git
metadata is unavailable.

Both makefiles generate `nc_version.h` and `version.mk` in the build
directory. The Windows numeric version uses the base release or 0.0.0,
with a fourth component of zero. The string fields retain the full
description. Go builds receive the version via the linker. A direct
`go build` defaults to `dev`. Run `make version-check` to compare the
native CLI and server version output with the generated version.

Local `make dist` packages the host CLI and both Linux servers plus the Windows
client. With `CLIENT_DIR=path` it instead collects both prebuilt Linux clients
from that directory, as the release workflow does.

CI builds the Windows client with MinGW and MSVC, runs Windows unit tests
with MSVC, tests both native Linux clients and checks versions. The amd64
Linux job also runs the Go race detector, Windows and Linux transfers under
Wine, and `make check-sanitize` for the native CLI.
