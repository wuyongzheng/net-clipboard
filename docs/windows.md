# Windows client

Supported content:

- plain text, HTML (e.g. from a browser), rich text (RTF) and images
- Microsoft Office content: PowerPoint slides and shapes, Word text with
  formatting, Excel cells. They paste with the usual paste options (*Keep
  Source Formatting*, *Use Destination Theme*, *Picture*, …), as if both
  apps ran on one PC.
- files and folders copied in Explorer, plus Outlook attachments and files
  inside ZIP folders. Ctrl+V on the paster PC pastes them like a local
  file copy: into Explorer, the desktop, an email or a chat.

Embedding or linking as an OLE object (*Paste Special* → "… Object") is not
supported. See [docs/protocol.md](protocol.md#clipboard-formats) for the
exact list of clipboard formats.

## Client setup (Windows 10 or later)

1. Download `net-clipboard.exe` from [Releases](../../../releases/latest), or
   build it (see [docs/building.md](building.md)). The release files
   are listed with their SHA-256 in `SHA256SUMS`. The exe is not code-signed,
   so Windows SmartScreen may warn on first start (*More info* → *Run
   anyway*).
   Put it in a folder you can write to, e.g.
   `%LOCALAPPDATA%\net-clipboard`. Settings (`net-clipboard.ini`) and the log
   (`net-clipboard.log`) are kept next to the exe.
2. Run it. On first start, fill in the settings dialog.

   - Choose **Copier** to send only, **Paster** to receive only, or **Both**
     to send and receive. No mode is preselected. The mode is locked
     after setup. To switch, quit the program, edit `mode=` in
     `net-clipboard.ini` to `copier`, `paster` or `both`, then restart.
   - **Server URL**: e.g. `http://clip.example.com:8080` (or `https://host:8443`,
     or `http://...`).
   - Enter the same **Clipboard key** on each PC. Case and spaces count,
     including spaces at either end. Windows protects the derived credentials
     with your Windows login (DPAPI). The key you type is never saved.
     When editing settings, leave this field blank to keep the current
     clipboard or enter a new key to switch clipboards.
   - **Send hotkey** defaults to Ctrl+Alt+Shift+C. **Fetch hotkey** defaults
     to Ctrl+Alt+Shift+V. Only the shortcuts for your mode are active.
   - **Press Ctrl+V after fetching** is on by default in Paster and Both modes.
   - **Proxy**: see below. The default is fine in most networks.
3. To start it with Windows, put a shortcut to the exe in
   `shell:startup` (Win+R, type `shell:startup`).

### Hotkeys and tray icons

The blue up arrow means Copier, the green down arrow means Paster, and
the purple pair of arrows means Both. The arrows turn orange while busy.
In Both mode the tray menu includes Send and both Fetch actions. Each
transfer finishes before another can start.

| Copier | Paster | Both |
|:---:|:---:|:---:|
| ![Tray menu with Send clipboard](images/tray-copier.png) | ![Tray menu with Fetch and paste and Fetch to clipboard](images/tray-paster.png) | ![Tray menu with Send clipboard and both Fetch actions](images/tray-both.png) |

Choose distinct shortcuts. In Paster and Both modes, Ctrl+V is reserved
for pasting. If another application has claimed one shortcut, the other
still works. You can also use the tray menu.

An existing Copier or Paster keeps its old `hotkey` setting until you save
Settings. The new keys are `send_hotkey` and `fetch_hotkey`. If you switch
an old INI directly to `mode=both`, the old single key has no direction,
so the program uses the two defaults unless you specify the new keys.

### Proxy settings

| Setting | Use it when |
|---|---|
| **Use Windows proxy settings** (default) | The browser works. The program uses the same settings (Windows Settings > Network > Proxy), including automatic configuration (PAC/WPAD). |
| **Manual proxy** `host:port` | You need a different proxy from the browser's, e.g. `proxy.example.com:8080`. HTTPS goes through it with CONNECT. |
| **No proxy** | The server is reachable directly. |

**Log in to the proxy with my Windows account (NTLM/Kerberos)**: on by
default. The proxy login uses your current Windows account automatically, as
the browser does, with no password stored. Turn it off if the proxy does not
need a login, or if your security policy forbids sending Windows credentials
to it. With it off, a proxy that asks for a login gets HTTP 407.

If your company inspects HTTPS traffic, its certificate is trusted through the
Windows certificate store, so there is nothing to configure for that.

## Clipboard info

Choose **Clipboard info** in any mode to check the current server
clip without downloading the payload. The read-only dialog shows its source,
copy time, revision, size, formats, file and directory counts, a bounded
list of top-level names and the expiration time when reported. This works
even when the copier's local clipboard has changed. It leaves the local
clipboard and any staged files untouched.

The transfer tooltip shows the download percentage when the size is known.
The uploader uses one WinINet request to support proxy login.

## Linux interoperability

Files transfer in either direction. Linux byte strings can be pasted on
Windows as Unicode text if they are valid UTF-8 without embedded NULs.
Line endings are preserved. To send arbitrary binary data to Windows,
copy a named file. A rejected byte string leaves the clipboard unchanged.

## Windows usage

### Send in Copier or Both mode

1. Copy something as usual (Ctrl+C), including files in Explorer.
2. Press **Ctrl+Alt+Shift+C**, or choose *Send clipboard* from the tray icon
   menu. A notification confirms what was sent.

### Receive in Paster or Both mode

1. Click into the place you want to paste.
2. Press **Ctrl+Alt+Shift+V**. The clip is fetched, put on the clipboard and
   pasted with Ctrl+V. The notification shows what was pasted and how long ago
   it was copied.

From the tray menu: *Fetch and paste* pastes into the window that was active
before you opened the menu; *Fetch to clipboard* only fills the clipboard.

In Both mode you can fetch your own most recent upload. Sending after a
fetch uploads the current clipboard again, including any staged files.
There is no automatic upload.

**Files.** Received files are written to `%TEMP%\net-clipboard\` and put on
the clipboard as a file copy, so Ctrl+V works as with local files. They stay
there until the next fetch, so you can paste them several times; the next
fetch, restarting the program, or shutting down or logging off Windows
deletes them. They are marked as
downloaded from the Internet: Office opens them in Protected View, and
Windows warns before running a program.

A clip may be at most 32 MB after compression (see
[size limits](troubleshooting.md#size-limits)).

The program does not paste if you switch to a different window while it is
fetching; the content is still on the clipboard. Windows does not let it
type into programs running as administrator; press Ctrl+V yourself there.
Terminals that paste with Ctrl+Shift+V also need a manual paste.

## Troubleshooting

If the "Cannot reach the net-clipboard server" dialog appears, check the
HTTP status and any redirect destination. **Open in browser** opens the
configured server URL. Confirm access if prompted, then retry. Use
**Settings** to correct the URL. See [connection troubleshooting](troubleshooting.md#cannot-reach-the-net-clipboard-server-dialog).

For anything else, open the log from the tray menu (*Open log*). It omits
clipboard content, passwords and keys. Review hostnames, filenames and network
details before sharing it. Common messages and their meaning are listed in
[docs/troubleshooting.md](troubleshooting.md).
