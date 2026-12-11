# Architecture

## Repository layout

```
client/src/       Windows client (C++17, Win32 API only)
client/res/       resources: dialog, icons, manifest, version info
client/tests/     unit + end-to-end tests (console exe, runs under wine)
server/           Go server (standard library only)
tools/            make_icons.py: regenerates client/res/*.ico
docs/             developer documentation
Makefile          builds everything from Linux
```

## Client

A single tray program. All Windows functionality comes from system DLLs; no
third-party code.

| Module | Responsibility | Windows API |
|---|---|---|
| `main.cpp` | tray icon, menu, hotkey, notifications, status feedback, jobs, interception dialog | Shell_NotifyIcon, RegisterHotKey, TaskDialogIndirect |
| `settings.cpp` | settings dialog, key derivation on OK | dialog resource |
| `config.cpp` | INI next to the exe; DPAPI-protected keys | GetPrivateProfileString |
| `crypto.cpp` | PBKDF2, HMAC, AES-GCM, random, DPAPI | CNG (bcrypt), crypt32 |
| `payload.cpp` | payload (de)serialization, compression, size budget | none |
| `compress.cpp` | LZNT1 compression | ntdll `RtlCompressBuffer` |
| `formats.cpp` | the allow-list of clipboard formats, with priorities | none |
| `clipboard.cpp` | clipboard formats to/from payload entries; CF_HDROP for staged files | user32 clipboard, GDI (EMF) |
| `files.cpp` | copier: files and virtual files to entries; paster: staging folder, Mark of the Web | file API, shell32 (DragQueryFile), OLE (OleGetClipboard) |
| `image.cpp` | CF_DIB to PNG and PNG to CF_DIB | WIC |
| `net.cpp` | HTTP GET/PUT, proxy options, HTTP logging, upload guard | WinINet |
| `paste.cpp` | foreground tracking, simulated Ctrl+V | SetWinEventHook, SendInput |
| `hotkey.cpp` | parses "Ctrl+Alt+Shift+V" | none |
| `log.cpp` | rotating log file | none |

### Threads

- **UI thread**: message loop, tray, dialogs, writing the clipboard on the
  paster, and the paste state machine.
- **Job thread**, one per operation, initialized with `OleInitialize` (for
  virtual files and WIC). Copier: reads the clipboard and files, then packs,
  encrypts and PUTs. Paster: GET, decryption, parsing and writing files to
  the staging folder. It posts `WM_APP_DONE` with the `Job*` back to the UI
  thread. Only one job runs at a time (`g_busy`).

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
downloads report bytes.

### Send (copier)

1. Hotkey or menu, then `start_send()`, which checks the mode and starts the
   job. Everything else runs on the job thread.
2. `read_clipboard()` collects the formats on the allow-list (`formats.cpp`),
   converting CF_DIB to PNG and EMF to bytes. Office renders some formats only
   when asked, so this can take a moment. Each format's size and read time is
   logged.
3. `read_clipboard_files()` adds files: those in `CF_HDROP`, otherwise
   virtual files (see docs/protocol.md). Real files are listed first, and
   their total is checked against the 256 MB raw limit before anything is
   read.
4. `fit_payload()` serializes and compresses the payload. If it exceeds
   32 MB, the lowest-priority formats are dropped; files never are. If it
   still does not fit, the error gives both sizes and the limit.
5. `encrypt_blob()` and `net_put_clip()`. A `413` from the server is
   reported as the server's limit (`-max-clip`).
6. Show a notification with the result.

The copier never sends Ctrl+C itself: by the time the user presses the hotkey,
the source window may no longer be active, so copying stays a separate step.

### Fetch and paste (paster)

1. Hotkey: the target is the current foreground window. Menu: the target is the
   last external foreground window before the menu opened, tracked with
   `EVENT_SYSTEM_FOREGROUND` and ignoring our own windows and taskbar or tray
   windows.
2. On the job thread: `net_get_clip()`, `decrypt_blob()`, `parse_payload()`
   and `stage_files()`. The last cleans `%TEMP%\net-clipboard\` and writes
   any files to a new folder below it.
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
2. `start_send()` returns unless the mode is Copier.
3. `net_lock_mode()` is called once at startup and is write-once. Later calls
   cannot change it.
4. `net_put_clip()` refuses unless the locked mode is Copier.
5. `request()`, the single place that performs HTTP, refuses any verb other
   than GET unless the locked mode is Copier.
6. The settings dialog cannot change the mode after first setup. Only editing
   the INI and restarting can.

Proxy settings do not affect the guard: it runs before any connection is
made.

`tests.exe` checks that a PUT fails in paster mode without touching the
network.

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

- `store.go`: `map[id]*list.Element` plus `container/list` LRU, guarded by a
  mutex. `Put` replaces and then evicts from the back while over `-max-total`
  or `-max-entries`; it never evicts the entry just written. `Get` also
  counts as use.
- `handler.go`: routes using Go 1.22 method patterns (which produce 405
  automatically), the `X-Net-Clipboard` marker on every response, ID
  validation, body size limit, and request logging. An oversized body is
  read and discarded (up to 1 GB) before the `413`; WinINet reports a
  connection reset if the server answers while it is still sending.
- `main.go`: flags; HTTP and/or HTTPS listeners sharing one store. The
  certificate is read only at start-up.

Memory only, by design: restarting the server clears all clips.
