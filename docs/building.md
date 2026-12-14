# Building and testing

The Windows client builds with either toolchain, from the same sources:

| Toolchain | Where | Build file | Output |
|---|---|---|---|
| MinGW-w64 + GNU make | Linux (cross-compile), or Windows in an MSYS2 MINGW64 shell | `Makefile` | `build/` |
| Microsoft C++ Build Tools (MSVC) + NMAKE | Windows | `Makefile.msvc` | `build\msvc\` |

Both produce a self-contained `net-clipboard.exe`: the C/C++ runtime is linked
statically (`-static` / `/MT`) and only Windows system DLLs are used. There are
no third-party libraries. The server is Go (standard library only) and builds
anywhere Go runs; it is built with `CGO_ENABLED=0` as a static binary.

Keep the code compilable with both: no GCC- or MSVC-only extensions outside
`#if` guards (see `NC_PRINTF` in `client/src/log.h`).

## MinGW-w64 (GNU make)

Requirements:

| Tool | Used for |
|---|---|
| `x86_64-w64-mingw32-g++`, `x86_64-w64-mingw32-windres` (mingw-w64) | Windows client |
| Go 1.22 or newer (`go` in `PATH`, or `/usr/local/go/bin/go`) | server |
| wine (64-bit), Linux only | running client tests |
| python3 (standard library) | `make e2e` (imitates an intercepting proxy) and regenerating icons |

```
make            build/net-clipboard.exe and build/net-clipboard-server
make tests      build/tests.exe
make check      go vet + go test, then tests.exe under wine
make e2e        start the server on 127.0.0.1:18080 and run tests.exe --e2e against it:
                once directly, once with the server as a manual HTTP proxy;
                then against client/tests/intercept_server.py on 127.0.0.1:18081, which
                redirects like a proxy's confirmation page and must be reported as
                interception; the client's HTTP log is written to build/e2e-client.log
make clean
```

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

- `server/server_test.go`: LRU eviction, replacement, entry limit, HTTP
  status codes, size suffix parsing.
- `client/tests/test_main.cpp` (under wine):
  - hex encoding
  - PBKDF2 and HMAC known-answer vectors
  - key derivation
  - AES-GCM round trip, plus rejection of tampering, wrong keys and the
    wrong ID
  - payload round trip and rejection of malformed payloads
  - hotkey parsing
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

## Icons

`client/res/*.ico` (normal and busy variants) are generated and committed. After
changing `tools/make_icons.py`, run `python3 tools/make_icons.py`.

## Versioning and releases

The client's version is defined once, in `client/res/version.h` (the three
numbers and the `NC_VERSION` string); `app.rc` and the C++ code use it. The
server's is `version` in `server/main.go`. `make version-check` (part of
`make check` and of CI) fails if they disagree. The manifest's assembly
version is fixed at 1.0.0.0 and is not the product version.

To release version X.Y.Z:

1. Set X.Y.Z in `client/res/version.h` and `server/main.go`, run
   `make check`, and commit.
2. `git tag vX.Y.Z && git push origin master vX.Y.Z`
3. The *Release* workflow (`.github/workflows/release.yml`) checks that the
   tag matches the version, tests the server, runs `make dist` and creates a
   **draft** release with `net-clipboard.exe`,
   `net-clipboard-server-linux-amd64`, `net-clipboard-server-linux-arm64` and
   `SHA256SUMS`, with notes generated from the commits.
4. On GitHub, open *Releases*, edit the draft's notes if needed, and press
   *Publish release*.

`make dist` builds the same files locally in `build/dist/`.

The *CI* workflow (`.github/workflows/ci.yml`) builds the client and the
server and runs the server tests on every push to master and on every pull
request. The client's unit tests need wine and are run locally only.
