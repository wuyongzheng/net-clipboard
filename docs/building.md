# Building and testing

Everything builds on Linux.

## Requirements

| Tool | Used for |
|---|---|
| `x86_64-w64-mingw32-g++`, `x86_64-w64-mingw32-windres` (mingw-w64) | Windows client |
| Go 1.22 or newer (`go` in `PATH`, or `/usr/local/go/bin/go`) | server |
| wine (64-bit) | running client tests |
| python3 | only for regenerating icons |

There are no third-party libraries. The client links only Windows system
libraries, statically with the MinGW runtime, so `net-clipboard.exe` needs no
DLLs. The server is built with `CGO_ENABLED=0` as a static binary.

## Make targets

```
make            build/net-clipboard.exe and build/net-clipboard-server
make tests      build/tests.exe
make check      go vet + go test, then tests.exe under wine
make e2e        start the server on 127.0.0.1:18080 and run tests.exe --e2e against it:
                once directly, once with the server as a manual HTTP proxy;
                the client's HTTP log is written to build/e2e-client.log
make clean
```

Wine uses its own prefix in `build/wineprefix` (created on first use), so
`~/.wine` is not touched. Override `WINEPREFIX` or `E2E_PORT` if needed.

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
  manual proxy.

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

`client/res/copier.ico` and `paster.ico` are generated and committed. After
changing `tools/make_icons.py`, run `python3 tools/make_icons.py`.

## Versioning

The version is in `client/src/util.h` (`NC_VERSION`), `client/res/app.rc`,
`client/res/app.manifest` and `server/main.go`. Keep them in step.
