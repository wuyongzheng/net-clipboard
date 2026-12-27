# AGENTS.md

Instructions for AI coding agents working in this repository. This file is
the project memory: record durable decisions and preferences here, not in an
agent-private memory store.

## Owner's working preferences

- Keep notes and decisions in this file (AGENTS.md), not in agent memory.
- Keep version-specific upgrade instructions and release notes out of README.md.
- Commit messages must **not** contain AI co-author lines
  (no `Co-Authored-By:` for agents).
- Backward compatibility does not matter: change the protocol, blob format,
  INI keys or command-line flags freely. Update the docs in the same commit.
- Do not install software without approval. Per-user Go modules are fine
  if needed, but there are none now.
- Stop and ask before important decisions, especially adding any
  third-party dependency (C++ library, Go module, Python package).
- Agents may commit without asking.

## Project summary

Encrypted clipboard transfer through one shared server clip. Windows and the
headless Linux CLI each support Copier, Paster and Both. The original
one-way deployment uses a Copier on an Internet PC and a Paster on a
corporate PC behind an NTLM, TLS-inspecting HTTP proxy. See README.md (users),
docs/windows.md, docs/linux.md, docs/security.md, docs/server.md and
docs/troubleshooting.md (more user detail),
docs/architecture.md, docs/protocol.md, docs/building.md (developers).

## Build and test

```
make            # Windows + native Linux clients and server
make cli        # Linux client with system libraries
make check-cli  # native C++ unit tests
make e2e-cli    # Linux CLI against local server
make check-sanitize  # ASan + UBSan Linux unit and end-to-end tests
make check      # go vet/test + client unit tests under wine
make e2e        # client <-> server round trip under wine
make dist       # release files in build/dist (used by the release workflow)
```

The owner tags, pushes and publishes releases. The Git tag `vX.Y.Z` sets
the software version for all binaries. No version bump commit is needed.
`tools/version.py` (Python 3 standard library) generates local build versions
from Git. Run `make version` to print the version or `make version-check` to
verify the Linux CLI and server. See docs/building.md.

Two Windows client toolchains are supported: MinGW-w64 (`Makefile`, used here) and
MSVC (`Makefile.msvc`, NMAKE on Windows; it cannot be run here). When adding a
Windows or common source file, add it to **both** makefiles. Write portable C++17: guard
compiler-specific extensions with `#if`.

Go is at `/usr/local/go/bin/go`; the Makefile finds it even if `PATH` lacks it.
Run `make check` (and `make e2e` when touching net/crypto/payload) before
committing. No display is available here, so GUI behavior (tray, dialog,
hotkeys, clipboard, Ctrl+V) cannot be tested by agents; say so when changing it.

## Invariants (do not break)

1. **A paster never uploads.** Keep every layer of the upload guard described in
   docs/architecture.md. In particular `request()` in `client/windows/net.cpp`
   must refuse non-GET verbs or a request body unless the locked mode is
   Copier or Both. Keep the mode write-once and locked in the settings dialog
   after first setup.
2. **Never log** clipboard content, passwords or keys (client or server).
   HTTP logging goes through `redact_headers()` and `body_summary()` in
   `net.cpp`: clip IDs are shortened, auth tokens redacted, and clip bodies
   reduced to their size.
3. **No third-party code** without the owner's approval. Approved client
   dependencies are bundled zstd source for Windows and dynamically linked
   system libcurl, libcrypto (OpenSSL) and libzstd on Linux. Preserve notices
   and never commit dependency binaries. Server uses only the Go standard library.
4. The server stays content-agnostic: it never decrypts and needs no crypto
   beyond TLS.
5. **Proxy interception stays generic and manual.** The server marks every
   response with `X-Net-Clipboard` and never redirects; the client never
   follows redirects, never automates a proxy's confirmation page, and only
   opens the configured server URL in the browser. Never hard-code anything
   about a particular proxy (addresses, page names).
6. Clipboard formats are allow-listed in `client/common/clipboard_formats.cpp` (see
   docs/protocol.md). Do not transfer arbitrary formats: handles, OLE
   embedding/link formats and "Internal" app formats do not survive a
   transfer. Files travel as their own entry kinds, not as formats.
7. **Received file names are untrusted.** The Windows paster writes files only below
   `%TEMP%\net-clipboard\` and only after `valid_relative_path()` accepts
   every path (no `..`, drive letters, device names, ...). It marks them with
   `Zone.Identifier` (ZoneId=3) and deletes nothing outside that folder.

   Linux writes directly below an existing user-selected directory, validating
   paths and refusing symlinks. Only explicit --force may replace regular files.

## Decisions log

- 2026-12-27: Keep server logs printable ASCII, one line per request. Log
  IPs without ports or proxy markers. Only for loopback peers, use the
  rightmost X-Forwarded-For value if it is a valid IP. No flag. Shorten
  clip IDs to eight characters, keep /info, omit queries and cap decoded
  paths at 64 bytes after redaction. Round durations to microseconds (us).

- 2026-12-26: Server eviction is FIFO by upload, including memory-only mode.
  Neither GET changes order. Optional `-offload-dir` and `-max-memory` use
  one immediately unlinked Linux temporary file. `-max-total` covers both
  tiers. Use exact contiguous first-fit allocation, coalescing, no compaction
  or promotion. Keep encrypted metadata in RAM. Hold the store mutex through
  positional I/O, release before network writes. Drop failed offloads and
  retry each time. Warn above 10,000 entries or if estimated bookkeeping
  exceeds resident capacity, reject above 100,000. See docs/server.md for
  RAM estimates and Apache ProxyPass (prefix stripped by Apache).

- 2026-12-26: One manually entered Clipboard key replaces username and
  password. Accept any nonempty UTF-8 line once, preserving case and spaces.
  No strength checks, recovery or fingerprint. Use fixed PBKDF2 salt
  `net-clipboard/v2` and store only the derived ID and encryption key.
  Exit on legacy `username` settings without migration or a config version.
  HTTP v1, NCB2, NCM1 and NCP5 stay unchanged.
- 2026-12-26: Couple the Git release tag and all software versions. Keep
  HTTP, key derivation, blob, metadata and payload versions independent.
  During 0.x, use minor releases for features and breaking changes, patches
  for compatible fixes. Local builds use Git descriptions with `-dirty`.

- 2026-12-25: v0.5.0 requires an explicit Copier, Paster or Both choice.
  Both permits manual transfers in either direction, including fetching your
  own upload and re-sending staged files. One slot, latest upload wins.
  No server or protocol changes. Windows registers separate send_hotkey and
  fetch_hotkey shortcuts (Ctrl+Alt+Shift+C and Ctrl+Alt+Shift+V) and runs
  one job at a time. Reserve Ctrl+V for paste in receive-capable modes.
  Read legacy hotkey only for Copier or Paster.

- 2026-12-25: Keep the shared transfer path small and procedural. Prefer
  readable code over removing every repetition. Both clients use
  common/transfer.cpp and a single clipboard format allow-list with stable
  metadata IDs. Preserve each platform's independent upload guards.
  CI runs Linux sanitizers, Go race checks and Wine interoperability tests.

- 2026-12-25: v0.4.0 uses NCB2 with separately authenticated NCM1 and
  NCP5 sections, replaced together. Metadata is at most 384 plaintext
  bytes including a 200-byte name budget. Info works in all modes and
  never downloads the payload, stages files, changes the clipboard or
  refreshes LRU. Server -max-age defaults to 0, example 24h. Expiry is
  reported in Unix seconds. See docs/protocol.md.
- 2026-12-25: cs/ps carry arbitrary unnamed bytes. Preserve all line
  endings and write raw stdout even to a terminal. Windows accepts only
  UTF-8 strings without embedded NUL. CLI info supports --field and
  --json. Keep progress on stderr and the README short.

- 2026-12-25: C++17 clients in client/common, client/windows and client/linux.
  NCP4 replaces NCP3 with Zstandard level 3. Paths are strict UTF-8 with a
  u16 byte length, slash separators and no normalization. Both clients apply
  the same Windows component restrictions. Exercise Chinese paths both ways.
- 2026-12-25: Linux CLI copy/paste (cf/pf) always mean files. The original cs/ps
  text conversion was removed in v0.4.0. XDG config stores derived secrets
  with mode 0600 in a 0700 directory. Mode is fixed at init and locked before
  dispatch. Linux uses libcurl environment proxy conventions, no NTLM. No
  Linux staging or execute bits. GitHub Actions builds native amd64 and arm64
  CLIs. Support is based on system library compatibility, not distro identity.


- 2026-12-10: Client is C++17 built with mingw-w64 (win32 thread model, so use
  Win32 threads, not `std::thread`), statically linked. The server is Go with
  only the standard library.
- 2026-12-10: Key derivation is PBKDF2-SHA256 with 600k iterations (built into
  CNG) rather than Argon2, to avoid dependencies. Encryption is AES-256-GCM.
- 2026-12-10: Server storage is memory only, LRU-evicted, with no expiry and
  no reload on SIGHUP (restart after certificate renewal). Defaults: 32 MB per
  clip, 512 MB total, 10 000 entries.
- 2026-12-10: Copier hotkey does not send Ctrl+C; the user copies first.
  Paster simulates Ctrl+V after fetching (configurable).
- 2026-12-10: INI and log live next to the exe.
- 2026-12-10: Windows 10+ only, 64-bit only.
- 2026-12-10: Proxy setting: Windows settings (default), manual
  host:port, or none. The Windows-login (NTLM/Kerberos) proxy authentication
  can be switched on and off. There are no proxy username/password fields
  (not requested).
- 2026-12-10: Every HTTP exchange is logged (headers, body summaries), for
  diagnosis, not replay.
- 2026-12-10: Client builds with both MinGW-w64 (GNU make) and MSVC (NMAKE,
  `Makefile.msvc`, output in `build\msvc`). Both link the runtime statically.
- 2026-12-11: Proxy confirmation pages (302 to an "agree" page on first
  access) are detected by the missing marker header and shown in a dialog
  that opens the server URL in the browser. The owner confirmed in a real
  corporate network that confirming once in the browser makes later requests
  work.
- 2026-12-11: Office support: the allow-list includes PowerPoint 14.0 Slides
  Package, Art::GVML ClipFormat, Biff12, XML Spreadsheet and CF_ENHMETAFILE.
  This is a best guess, not tested on real Office; adjust it from the copier's
  format log. Priorities: slides > shapes > Word (RTF/HTML) > Excel, as the
  owner ranked them. OLE embedding/linking is deliberately not supported. The
  payload is LZNT1-compressed (ntdll) because wine lacks the cabinet.dll
  Compression API.
- 2026-12-10: MIT license, copyright Wu Yongzheng.
- 2026-12-11: Files. The copier sends CF_HDROP files (folders recursively,
  directory links not followed) or, without CF_HDROP, virtual files
  (FileGroupDescriptor/FileContents as HGLOBAL or IStream; IStorage, i.e.
  Outlook .msg, is skipped). The paster stages them in `%TEMP%\net-clipboard\`
  (cleaned on every fetch and at startup), adds the Mark of the Web, and puts
  CF_HDROP + Preferred DropEffect=copy on the clipboard, so paste works as
  locally. Files are never dropped to fit the size limit. Client and server
  limits are independent and unchanged (32 MB packed; 256 MB raw). The
  client does not query the server's limit; a 413 is reported as such, so
  the server drains oversized bodies before answering.
- 2026-12-14: Staged files are deleted on the next fetch, at startup and at
  shutdown/logoff (`WM_ENDSESSION`), but not on a local copy or when the
  program quits: the owner prefers the simple "at most one fetch in the
  folder" rule. The settings dialog shows the password state as grey hint
  text in the empty field.
- 2026-12-14: GitHub Actions: CI builds client and server and tests the
  server (Wine added to CI later). A `v*` tag creates a draft release with the
  exe, Linux amd64/arm64 servers and SHA256SUMS. The exe is not signed.
- 2026-12-11: Status feedback without much complexity: busy tray icon, start
  notification, step text in the tooltip, download byte counts. No upload
  percentage (single HttpSendRequest kept for NTLM), no cancel.
