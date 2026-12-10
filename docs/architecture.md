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
| `main.cpp` | tray icon, menu, hotkey, notifications, job dispatch | Shell_NotifyIcon, RegisterHotKey |
| `settings.cpp` | settings dialog, key derivation on OK | dialog resource |
| `config.cpp` | INI next to the exe; DPAPI-protected keys | GetPrivateProfileString |
| `crypto.cpp` | PBKDF2, HMAC, AES-GCM, random, DPAPI | CNG (bcrypt), crypt32 |
| `payload.cpp` | payload (de)serialization | none |
| `clipboard.cpp` | clipboard to/from payload entries, format allow-list | user32 clipboard |
| `image.cpp` | CF_DIB to PNG and PNG to CF_DIB | WIC |
| `net.cpp` | HTTP GET/PUT, proxy diagnostics, upload guard | WinINet |
| `paste.cpp` | foreground tracking, simulated Ctrl+V | SetWinEventHook, SendInput |
| `hotkey.cpp` | parses "Ctrl+Alt+Shift+V" | none |
| `log.cpp` | rotating log file | none |

### Threads

- **UI thread**: message loop, tray, dialog, all clipboard access, image
  conversion (COM apartment-threaded) and the paste state machine.
- **Job thread**, one per operation: encryption plus PUT, or GET plus decryption
  plus parsing. It posts `WM_APP_DONE` with the `Job*` back to the UI thread.
  Only one job runs at a time (`g_busy`); triggers while busy are ignored.

### Send (copier)

1. Hotkey or menu, then `start_send()`, which checks the mode.
2. `read_clipboard()` collects allowed formats and converts CF_DIB to PNG.
3. Serialize the payload, then on the job thread: `encrypt_blob()` and
   `net_put_clip()`.
4. Show a notification with the result.

The copier never sends Ctrl+C itself: by the time the user presses the hotkey,
the source window may no longer be active, so copying stays a separate step.

### Fetch and paste (paster)

1. Hotkey: the target is the current foreground window. Menu: the target is the
   last external foreground window before the menu opened, tracked with
   `EVENT_SYSTEM_FOREGROUND` and ignoring our own windows and taskbar or tray
   windows.
2. On the job thread: `net_get_clip()`, `decrypt_blob()` and `parse_payload()`.
3. UI thread: `write_clipboard()`.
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

`tests.exe` checks that a PUT fails in paster mode without touching the
network.

### Logging

`net-clipboard.log` next to the exe, rotated to `.log.1` at 1 MB. It logs
start-up configuration, proxy settings, clipboard format names, sizes,
durations, HTTP status, response headers of failed requests and Windows error
texts. **Never** log clipboard content, passwords or keys. URLs are logged
without most of the ID.

## Server

`server/` is a Go program using only the standard library.

- `store.go`: `map[id]*list.Element` plus `container/list` LRU, guarded by a
  mutex. `Put` replaces and then evicts from the back while over `-max-total`
  or `-max-entries`; it never evicts the entry just written. `Get` also
  counts as use.
- `handler.go`: routes using Go 1.22 method patterns (which produce 405
  automatically), ID validation, body size limit, and request logging.
- `main.go`: flags; HTTP and/or HTTPS listeners sharing one store. The
  certificate is read only at start-up.

Memory only, by design: restarting the server clears all clips.
