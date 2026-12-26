# Architecture

## Repository layout

```
client/common/       Portable C++17 code shared by both clients
client/windows/      Windows tray application and res/ resources
client/linux/        Headless Linux CLI
client/tests/        Common, native and interoperability tests
third_party/zstd/    Pinned C sources for the Windows build only
server/              Go server (standard library only)
tools/               Version generation, version tests and icon generation
docs/                User and developer documentation
Makefile             GNU make builds all three programs on Linux
Makefile.msvc        NMAKE builds the Windows client
```

## Shared client code

Both clients compile the same payload reader/writer, Zstandard wrapper,
UTF-8 and relative path validation, key derivation sequence and encrypted
blob framing. See [protocol.md](protocol.md) for the exact representation.
The common headers define byte buffers, keys and entry types, size limits
and cryptographic primitive signatures. The linker selects the platform's
implementation. The Windows application builds the vendored zstd C source,
while Linux uses system headers and links to libzstd dynamically.

The shared entry points are in `client/common/transfer.cpp`.

- `encode_clip()` packs the entries, generates metadata from the final
  selection and encrypts both sections. Windows supplies a list to record
  any formats dropped to fit. Linux requires every entry to fit.
- `decode_clip()` authenticates both sections and parses the complete
  payload before returning it to the caller. On failure the caller's
  payload stays unchanged.
- `clipboard_formats.cpp` defines the allow-list, stable metadata IDs,
  labels and priorities. Win32 clipboard registration stays in
  `client/windows/clipboard.cpp`.

The serializer writes the stored form once. It tries Zstandard in a
separate buffer bounded by the packed size limit and keeps the smaller
representation. The parser reads stored entries directly from the
decrypted bytes. Compressed entries use a decompression buffer.

## Client modes

Setup requires an explicit mode. Each process locks it before doing any
network I/O. The shared `can_send()` check allows Copier and Both, while
`can_fetch()` allows Paster and Both. An unset mode allows neither.
All three configured modes can request clipboard info.

The mode is local to the client. All clients using the same server and
clipboard key share one clip. Each successful upload replaces it. Both mode
can fetch its own upload and send files from the Windows staging folder.
Transfers always require a user action.

## Clipboard info on both platforms

`common/info.cpp` builds a bounded description of the final payload,
after format selection. `common/blob.cpp` encrypts metadata and payload
separately and binds them together in one PUT. Both clients fetch metadata
through a dedicated GET, with no full-fetch fallback.
The Windows info job displays a read-only dialog on the UI thread. It
never calls the clipboard or staging code. Linux adds script outputs in
`linux/output.cpp`. The expiration header is a server hint, separate
from authenticated creation time.

## Linux CLI

Each process performs one synchronous operation. `init` creates a private
configuration under the XDG config directory with exclusive creation.
The CLI verifies owner and permissions on every load. The saved clip ID and
key are sufficient to use the clip, so protect the file like a password.

The entry point locks the configured role before dispatch. Both dispatch
and the send function reject uploads before opening source files or reading
stdin on a paster. The PUT function checks the locked mode and the single
libcurl request function independently enforces it. A GET has no body.
libcurl uses environment proxies and verifies TLS using system settings.
Redirects are disabled, the marker is checked and 407 is handled separately.
Verbose output is limited to status and byte counts. A libcurl callback
updates interactive stderr at most five times per second after 500 ms.
Quiet mode suppresses progress and transfer summaries.

File and byte-string commands select entries explicitly. Linux preserves
arbitrary byte strings and converts Windows CF_UNICODETEXT to UTF-8
without rewriting line endings. Linux file extraction uses descriptor-relative
operations and exclusive creation. See [files and folders](protocol.md#files-and-folders).
There is no desktop clipboard, staging area, background service or cleanup job.

## Windows client

A single tray program using Windows APIs and statically compiled Zstandard.

| Module | Responsibility | Windows API |
|---|---|---|
| `main.cpp` | tray icon, menu, hotkeys, notifications, status feedback and dialogs | Shell_NotifyIcon, RegisterHotKey, TaskDialogIndirect |
| `jobs.cpp` | send, fetch and info workers | OleInitialize, GetComputerNameW |
| `settings.cpp` | settings dialog, key derivation on OK | dialog resource |
| `config.cpp` | INI next to the exe; DPAPI-protected keys | GetPrivateProfileString |
| `crypto.cpp` | PBKDF2, HMAC, AES-GCM, random, DPAPI | CNG (bcrypt), crypt32 |
| `payload.cpp` | shared payload serialization and parsing | none |
| `compress.cpp` | shared Zstandard compression | bundled libzstd |
| `clipboard.cpp` | clipboard formats to/from payload entries; CF_HDROP for staged files | user32 clipboard, GDI (EMF) |
| `files.cpp` | copier: files and virtual files to entries; paster: staging folder, Mark of the Web | file API, shell32 (DragQueryFile), OLE (OleGetClipboard) |
| `image.cpp` | CF_DIB to PNG and PNG to CF_DIB | WIC |
| `net.cpp` | HTTP GET/PUT, proxy options, HTTP logging, upload guard | WinINet |
| `paste.cpp` | foreground tracking, simulated Ctrl+V | SetWinEventHook, SendInput |
| `hotkey.cpp` | parses shortcuts and checks for conflicts | none |
| `log.cpp` | rotating log file | none |

### Threads

- The **UI thread** handles the message loop, tray, dialogs, clipboard
  writes and the paste state machine.
- Each operation runs on a **job thread** initialized with `OleInitialize`
  for virtual files and WIC. Send reads the clipboard and files, packs and
  encrypts them, then uploads the clip. Fetch downloads, decrypts and parses
  it and writes files to the staging folder. The job thread posts
  `WM_APP_DONE` with the `Job*` back to the UI thread. Only one job runs
  at a time (`g_busy`), including in Both mode.

### Status feedback

A transfer can take a while, so every trigger gets immediate feedback:

- The tray icon switches to an orange-arrow variant (`*_busy.ico`).
- A quiet notification appears: "Sending..." or "Fetching...".
- The job thread reports its step with `set_status()`, e.g. *Reading files (3
  of 10)*, *Uploading 12.3 MB* or *Downloading 1.2 MB of 12.3 MB*. The text
  goes to a mutex-protected string. At most one `WM_APP_STATUS` is pending at
  a time; the UI thread shows the latest text in the tray tooltip.
- When the job finishes, the result notification replaces the start
  notification and the icon returns to normal.
- A trigger while busy shows "Still working" with the current step.

There are no percentages for uploads: WinINet's single-call
`HttpSendRequest` is kept because it handles the NTLM proxy handshake. Only
downloads report bytes and a percentage when the total is known.

### Send (Copier or Both)

1. Hotkey or menu, then `start_send()`, which checks the mode and starts the
   job. Everything else runs on the job thread.
2. `read_clipboard()` collects the formats on the allow-list (`clipboard_formats.cpp`),
   converting CF_DIB to PNG and EMF to bytes. Office renders some formats only
   when asked, so this can take a moment. Each format's size and read time is
   logged.
3. `read_clipboard_files()` adds files: those in `CF_HDROP`, otherwise
   virtual files (see docs/protocol.md). Real files are listed first, and
   their total is checked against the 256 MB raw limit before anything is
   read.
4. `encode_clip()` uses `fit_payload()` to drop the lowest-priority
   clipboard formats if needed. It always keeps files, directories and
   the final remaining entry. If the result still exceeds the limit,
   the job stops before upload.
5. `net_put_clip()` uploads the encrypted blob. A `413` reports the
   server's limit (`-max-clip`).
6. Show a notification with the result.

The copier never sends Ctrl+C itself: by the time the user presses the hotkey,
the source window may no longer be active, so copying stays a separate step.

### Fetch and paste (Paster or Both)

1. Hotkey: the target is the current foreground window. Menu: the target is the
   last external foreground window before the menu opened, tracked with
   `EVENT_SYSTEM_FOREGROUND` and ignoring our own windows and taskbar or tray
   windows.
2. On the job thread: `net_get_clip()`, `decode_clip()`,
   `prepare_clipboard()` and `stage_files()`. The last cleans `%TEMP%\net-clipboard\` and writes
   any files to a new folder below it.
   That folder is therefore never more than one fetch: it is also emptied at
   startup (crashes, power loss) and on `WM_ENDSESSION` (shutdown, logoff).
   A later local copy does not delete it, nor does quitting the program.
3. UI thread: `write_clipboard()` with the formats and, if there are files,
   the staged top-level paths as `CF_HDROP` (a normal file copy).
4. `paste_begin()`, driven by a timer every 30 ms:
   - Wait until Shift/Ctrl/Alt/Win are released (at most 5 s); otherwise the
     target would get Ctrl+Alt+Shift+V.
   - If the target is in the foreground, `SendInput` Ctrl+V.
   - If the foreground is ours or the taskbar (menu case), activate the target
     once, then check again (at most 500 ms).
   - If the user switched to another program, do not paste; the content
     stays on the clipboard.

### Upload guard (paster must never upload)

Defense in depth, because a mis-click on the corporate PC must not send data:

1. Paster mode has no *Send* menu item, and its hotkey means fetch.
2. `start_send()` checks both the configuration and the locked mode with
   `can_send()`. The worker checks the lock again in `run_send()` before
   reading the clipboard.
3. `net_lock_mode()` is called once at startup and is write-once. Later calls
   cannot change it.
4. `net_put_clip()` refuses unless the locked mode is Copier or Both.
5. `request()`, the single place that performs HTTP, refuses any request
   body or non-GET verb unless the locked mode is Copier or Both.
6. The settings dialog cannot change the mode after first setup. Only editing
   the INI and restarting can.

Proxy settings do not affect the guard: it runs before any connection is
made.

`tests.exe` locks the process to Paster, tries to change it to Copier and
Both, and checks that a PUT still fails before any network access.

### Proxy

`ProxyOptions` (part of `Config`) is copied into each job:

| Mode | WinINet session |
|---|---|
| System | `INTERNET_OPEN_TYPE_PRECONFIG`: the user's settings, including PAC and WPAD |
| Manual | `INTERNET_OPEN_TYPE_PROXY` with a bare `host:port`, used for all protocols |
| None | `INTERNET_OPEN_TYPE_DIRECT` |

With `windows_auth` on, WinINet answers NTLM/Negotiate challenges from the
proxy with the logged-on user's credentials (keep-alive is required for the
NTLM handshake). If a 401 or 407 still surfaces, the request is resent at most
twice. With `windows_auth` off, or with no proxy, the request uses
`INTERNET_FLAG_NO_AUTH`, so no challenge is answered and a 407 is reported to
the user.

### Interception (proxy confirmation pages)

Some proxies answer the first request to an unfamiliar site with a redirect
to a page where the user must click "agree". The client deliberately does not
automate this:

1. `net.cpp` sends requests with `INTERNET_FLAG_NO_AUTO_REDIRECT`. A response
   without the server's `X-Net-Clipboard` header (other than 407) becomes
   `NetStatus::Intercepted`. The log line includes the status and any
   `Location`.
2. `main.cpp` (`show_intercepted_dialog`) shows a TaskDialog with *Open in
   browser*. This opens the **server URL from the settings**, never a URL
   from the response, so nothing injected on the network path gets opened.
   The browser goes through the proxy's flow and ends on the server's root
   page.
3. The user retries with the hotkey. There is no automatic retry, because the
   paste target may have changed by then.

Only one such dialog is shown at a time. Detection is generic: no proxy
addresses or page names are in the code.

### Configuration file

`net-clipboard.ini` lives next to the exe (UTF-16LE, section
`[net-clipboard]`), written by the settings dialog:

| Key | Meaning |
|---|---|
| `mode` | `copier`, `paster` or `both`, locked after setup |
| `server` | server URL |
| `key` | the derived secrets, see below |
| `send_hotkey` | Defaults to `Ctrl+Alt+Shift+C` (Copier or Both) |
| `fetch_hotkey` | Defaults to `Ctrl+Alt+Shift+V` (Paster or Both) |
| `hotkey` | Legacy fallback for the active shortcut in Copier or Paster mode |
| `paste_after_fetch` | `1`/`0` (Paster or Both) |
| `proxy` | `system`, `manual` or `none` |
| `proxy_address` | `host:port` for `manual` (kept when another mode is chosen) |
| `proxy_windows_auth` | `1`/`0`: NTLM/Kerberos login to the proxy |

The `key` setting is the hex encoding of `CryptProtectData(id || key)`.
The client derives the 32-byte clip ID and 32-byte AES key from the
[clipboard key](protocol.md#key-derivation-client-only). It discards the
entered text. DPAPI binds the stored credentials to the current Windows
user on this PC. If decryption fails, the client logs the failure and
prompts for the clipboard key again.

The settings dialog leaves the Clipboard key field empty and shows a
grey hint. An empty field keeps the current credentials if valid.
Both platforms reject old INI files containing `username` before using
their saved credentials. See [upgrading the clients](troubleshooting.md#upgrading-the-clients).

### Logging

`net-clipboard.log` next to the exe, rotated to `.log.1` at 1 MB. It logs:

- start-up configuration and connection settings (plus the Windows proxy
  settings when System is used)
- clipboard format names, sizes and durations
- Windows error texts
- every HTTP exchange: request line and headers as sent by WinINet, a body
  summary, response status line and headers, a body summary, and elapsed
  time. Each 401/407 round of an authentication handshake is logged as its own
  exchange.

Body summaries never include clip data: request bodies and 200 GET responses
carrying the server's marker header are logged as just their size. Other response bodies are logged if they look
like text, up to 1 KB, because proxy error pages explain failures.

`redact_headers()` shortens every 64-hex-character run (clip ID) to 8
characters and replaces the token in `Authorization`, `Proxy-Authorization`,
`WWW-Authenticate` and `Proxy-Authenticate` with `<redacted N chars>`. NTLM
messages contain user, domain and host names, and the logs are meant to be
shareable. **Never** log clipboard content, passwords or keys.

The tunnel (CONNECT) exchange with the proxy for HTTPS happens inside WinINet
and is not visible; its failures surface as WinINet error codes.

## Server

`server/` is a Go program using only the standard library.

- `store.go` maps IDs to elements in two FIFO lists. All disk entries
  precede all resident entries in upload order. Replacement starts a new
  lifetime at the back of the memory queue. Before inserting, remove expired
  entries and make room under the total byte and entry limits. Then offload
  the oldest resident blobs until they fit. The common lifetime makes the
  oldest entry the first to expire. Reads also check the deadline, and an
  optional once-per-minute sweep removes expired clips.
- `offload.go` manages a single immediately unlinked temporary file. An
  offset-sorted slice tracks free regions in `[0, maxTotal)`. First fit
  allocates the exact blob length. Freeing merges adjacent regions, so
  at most N+1 regions remain free for N disk clips. If no region fits,
  evict disk clips in FIFO order, checking only the newly merged region
  after each eviction. There is no compaction or persistent index.
- One mutex protects both queues, the index, counters and positional file
  I/O. A full read takes an immutable snapshot before releasing the mutex,
  using a fresh buffer for a disk blob. Network writes happen after unlock.
  Disk latency can delay other store operations. Offloading copies only
  the metadata into a separate allocation so info never reads disk or
  retains the original blob. Reads never promote or reorder clips.
- `handler.go`: routes using Go 1.22 method patterns (which produce 405
  automatically), the `X-Net-Clipboard` marker on every response, ID
  validation, body size limit, and request logging. An oversized body is
  read and discarded (up to 1 GB) before the `413`; WinINet reports a
  connection reset if the server answers while it is still sending.
- `main.go`: flags; HTTP and/or HTTPS listeners sharing one store. The
  certificate is read only at start-up.

Restarting the server clears all clips. See [server storage and memory
budgeting](server.md#storage-and-eviction).
