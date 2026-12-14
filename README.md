# net-clipboard

One-way clipboard transfer from an Internet-connected Windows PC to a Windows
PC on a restricted (proxied) network, through a small server you run.

<!-- screenshot: docs/images/tray-menus.png
     Two tray menus side by side (or two images in a table): the copier menu
     (Send clipboard, Settings..., Open log, Exit) and the paster menu
     (Fetch and paste, Fetch to clipboard, Settings..., Open log, Exit).
     PNG at 100% display scaling, cropped tight. Then replace this comment:
| Copier (Internet PC) | Paster (corporate PC) |
|---|---|
| ![Copier tray menu](docs/images/tray-copier.png) | ![Paster tray menu](docs/images/tray-paster.png) |
-->

- **Copier** (Internet PC): press a hotkey to send the current clipboard to the
  server.
- **Paster** (restricted PC): press a hotkey to fetch it from the server, put
  it on the clipboard and paste it (Ctrl+V) into the active window.

Both PCs run the same `net-clipboard.exe`; the mode is chosen on first start.
A paster never uploads anything: it has no upload command, and the network
layer refuses every request other than GET in paster mode.

Supported content:

- plain text, HTML (e.g. from a browser), rich text (RTF) and images
- Microsoft Office content: PowerPoint slides and shapes, Word text with
  formatting, Excel cells. They paste with the usual paste options (*Keep
  Source Formatting*, *Use Destination Theme*, *Picture*, …), as if both
  apps ran on one PC.
- files and folders copied in Explorer, plus Outlook attachments and files
  inside ZIP folders. Ctrl+V on the corporate PC pastes them like a local
  file copy: into Explorer, the desktop, an email or a chat.

Embedding or linking as an OLE object (*Paste Special* → "… Object") is not
supported. See [docs/protocol.md](docs/protocol.md#clipboard-formats) for the
exact list of clipboard formats.

## Why

Many companies split work across two machines: a locked-down PC on the
corporate network, where all Internet traffic goes through an HTTP proxy, and
a separate PC with unrestricted Internet access. Rules like this usually
target data *leaving* the company. Bringing material *in* is part of daily
work: a snippet from documentation, an error message you looked up, a
screenshot, a table from a web page.

In practice that often means retyping text by hand, emailing yourself, or
going through a chat or file-sharing service that may itself be blocked, may
mangle formatting, and keeps a copy of your data on someone else's servers.

net-clipboard makes this one keystroke on each side, and is designed for that
setting:

- **Strictly one-way.** The corporate PC only ever downloads. It cannot upload
  clipboard content, even by mistake. This is enforced in the code, not just
  hidden in the UI (see [docs/architecture.md](docs/architecture.md#upload-guard-paster-must-never-upload)).
- **Works through corporate proxies.** By default it uses the Windows proxy
  settings, PAC scripts, NTLM/Kerberos proxy login and the company's
  HTTPS-inspection certificate, exactly like the browser, so usually there is
  nothing to configure. A manual proxy or a direct connection can be set
  instead.
- **Your server, your data.** You run the small server yourself. Content is
  end-to-end encrypted with a key that only your two PCs know, and it is kept
  in memory only.
- **Keeps formatting.** Rich text, HTML tables, Office content, images and
  files arrive as they were copied, not just plain text.
- **Nothing to install.** It is a single portable `.exe` with no runtime
  dependencies, plus a single static Linux binary for the server.

## How it works

```mermaid
flowchart LR
  subgraph home["Internet"]
    C["Internet PC<br/>net-clipboard (copier)"]
  end
  S[("net-clipboard server<br/>(yours)<br/>encrypted clips, in memory")]
  subgraph corp["Corporate network"]
    X["HTTP proxy<br/>NTLM login, HTTPS inspection"]
    P["Corporate PC<br/>net-clipboard (paster)"]
  end
  C -- "① hotkey: upload encrypted clip (PUT)" --> S
  S -- "② hotkey: download (GET only)" --> X --> P
```

1. On the Internet PC you copy something and press the copier's hotkey. The
   clipboard is encrypted and uploaded to your server.
2. On the corporate PC you press the paster's hotkey. It downloads the clip
   through the company's proxy, decrypts it, puts it on the clipboard and
   presses Ctrl+V.
3. Both PCs use the same username and password. From them each PC derives
   (PBKDF2-SHA256, 600 000 iterations) a clip ID, which is sent to the server,
   and an AES-256 key, which never leaves the PC.
4. The server keeps one clip per ID, in memory only. A new copy replaces the
   old one; when the server's limits are reached, the least recently used
   clips are dropped.

## Security model

Clips are encrypted and authenticated (AES-256-GCM) on the copier and
decrypted on the paster. Nothing in between can read them.

| | Server operator | Corporate proxy (even with HTTPS inspection) | Anyone with your username and password |
|---|---|---|---|
| Clip content | no | no | yes |
| Clip ID | yes | yes | yes |
| Sizes, times, IP addresses | yes | yes, and the server's host name | — |
| Replace your clip | no (detected) | no (detected) | yes |

**What leaves the corporate PC:** only GET requests carrying the clip ID,
plus the proxy login, which goes to the proxy, not to the server. No
clipboard data leaves; this is enforced in the code (see
[docs/architecture.md](docs/architecture.md#upload-guard-paster-must-never-upload)).

**Limits and your responsibilities**

- **Your password is the whole security.** Anyone who has the clip ID and
  the encrypted clip (the server, or the proxy) can guess passwords offline.
  PBKDF2 slows this down but cannot save a weak password. Use a long,
  random one.
- **Trust the copier PC.** Whatever is on its clipboard arrives on the
  corporate PC. The proxy cannot scan encrypted clips. Received files are
  marked as downloaded from the Internet (Office opens them in Protected View)
  and are scanned by the corporate PC's antivirus when written to disk.
- **Auto-paste presses Ctrl+V in the active window.** Pasting text into a
  terminal can run commands, just as with a manual paste. Auto-paste can be
  turned off in Settings.
- **A misbehaving server can withhold a clip or serve an older one of
  yours, but cannot forge one.** The notification shows when the clip was
  copied (e.g. "1 min ago"), so a stale clip is visible.
- **The server has no access control.** Anyone can upload clips under
  random IDs, which uses memory and can evict yours early. They cannot read
  or replace yours. Use firewall rules if this matters.

Using net-clipboard may be restricted by your employer's IT policy. Check
before using it at work.

## Server setup (Linux)

Build it (see [docs/building.md](docs/building.md)) or copy
`build/net-clipboard-server` to the server. It is a single static binary.

```
net-clipboard-server [options]

  -http ADDR         plain HTTP listen address, e.g. :8080
  -https ADDR        HTTPS listen address, e.g. :443 (needs -cert and -key)
  -cert FILE         certificate chain, e.g. /etc/letsencrypt/live/HOST/fullchain.pem
  -key FILE          private key, e.g. /etc/letsencrypt/live/HOST/privkey.pem
  -max-clip SIZE     largest accepted clip (default 32M)
  -max-total SIZE    memory for all clips (default 512M)
  -max-entries N     number of clips (default 10000)
  -version           print version
```

At least one of `-http` and `-https` is required; both may be used at once.
The server logs one line per request to stderr (no clip content, and only the
first 8 characters of the clip ID).

### Example: systemd with Let's Encrypt

`/etc/systemd/system/net-clipboard.service`:

```ini
[Unit]
Description=net-clipboard server
After=network-online.target
Wants=network-online.target

[Service]
ExecStart=/usr/local/bin/net-clipboard-server -https :443 -cert %d/cert.pem -key %d/key.pem
LoadCredential=cert.pem:/etc/letsencrypt/live/clip.example.com/fullchain.pem
LoadCredential=key.pem:/etc/letsencrypt/live/clip.example.com/privkey.pem
DynamicUser=yes
AmbientCapabilities=CAP_NET_BIND_SERVICE
Restart=on-failure

[Install]
WantedBy=multi-user.target
```

`LoadCredential` lets the unprivileged service read the root-only key files.
The certificate is read at start, so restart the service after renewal, e.g.
with `/etc/letsencrypt/renewal-hooks/deploy/net-clipboard.sh`:

```sh
#!/bin/sh
systemctl restart net-clipboard
```

Restarting clears all stored clips; send again if needed.

Check from a browser: `https://clip.example.com/` should show
"net-clipboard server is reachable".

## Client setup (Windows 10 or later)

1. Build `net-clipboard.exe` with MinGW-w64 or Microsoft C++ Build Tools (see
   [docs/building.md](docs/building.md)). Put it in a folder you can write to, e.g.
   `%LOCALAPPDATA%\net-clipboard`. Settings (`net-clipboard.ini`) and the log
   (`net-clipboard.log`) are kept next to the exe.
2. Run it. On first start the settings dialog appears:

   <!-- screenshot: docs/images/settings.png
        The settings dialog of a configured paster (password field showing
        its grey hint). Then replace this comment with:
   ![Settings dialog](docs/images/settings.png)
   -->

   - **Mode**: *Copier* on the Internet PC, *Paster* on the corporate PC.
     Choose carefully; afterwards the mode can only be changed by editing
     `mode=` in `net-clipboard.ini` and restarting the program.
   - **Server URL**: e.g. `https://clip.example.com` (or `https://host:8443`,
     or `http://...`).
   - **Username** and **password**: the same on both PCs. They are
     case-sensitive. The password is not stored; a derived key is, protected
     with your Windows login (DPAPI), so the INI file is useless on another
     PC or account.
   - **Hotkey**: default Ctrl+Alt+Shift+C (copier) or Ctrl+Alt+Shift+V
     (paster).
   - **Press Ctrl+V after fetching** (paster): on by default.
   - **Proxy**: see below. The default is fine in most networks.
3. To start it with Windows, put a shortcut to the exe in
   `shell:startup` (Win+R, type `shell:startup`).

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

## Usage

Copier (Internet PC):

1. Copy something as usual (Ctrl+C), including files in Explorer.
2. Press **Ctrl+Alt+Shift+C**, or choose *Send clipboard* from the tray icon
   menu. A notification confirms what was sent.

Paster (corporate PC):

1. Click into the place you want to paste.
2. Press **Ctrl+Alt+Shift+V**. The clip is fetched, put on the clipboard and
   pasted with Ctrl+V. The notification shows what was pasted and how long ago
   it was copied.

From the tray menu: *Fetch and paste* pastes into the window that was active
before you opened the menu; *Fetch to clipboard* only fills the clipboard.

While a transfer runs, the tray arrow turns orange, a "Sending..." or
"Fetching..." notification appears, and the tray icon's tooltip shows the
current step (e.g. *Uploading 12.3 MB*). A notification with the result
replaces it.

<!-- screenshot: docs/images/notification.png
     The paster's result notification, e.g. "Pasted" with
     "2 files, 1 folder (1.5 KB), copied 1 min ago on HOME-PC". Then replace this
     comment with:
![Notification after a fetch](docs/images/notification.png)
-->

**Files.** Received files are written to `%TEMP%\net-clipboard\` and put on
the clipboard as a file copy, so Ctrl+V works as with local files. They stay
there until the next fetch, so you can paste them several times; the next
fetch, restarting the program, or shutting down or logging off Windows
deletes them. They are marked as
downloaded from the Internet: Office opens them in Protected View, and
Windows warns before running a program.

Sizes: a clip may be at most 32 MB after compression (the server's default
`-max-clip` is the same; a server with a smaller limit refuses larger clips),
and files at most 256 MB before compression. Symbolic links and junctions
inside copied folders are skipped. Whole Outlook messages (as `.msg` files)
cannot be sent; save them as files first.

The program does not paste if you switch to a different window while it is
fetching; the content is still on the clipboard. Windows does not let it
type into programs running as administrator; press Ctrl+V yourself there.
Terminals that paste with Ctrl+Shift+V also need a manual paste.

## Troubleshooting

### "Cannot reach the net-clipboard server" dialog

Some corporate proxies stop the first visit to an unfamiliar site and
redirect to a page where you must click "agree" (or log in). The program
notices when something other than the server answers, and shows a dialog
instead of failing with an obscure error. Click **Open in browser**: your
server's URL opens, the proxy shows its page, you confirm, and the browser
ends on "net-clipboard server is reachable". Then press the hotkey again.
Proxies usually remember the confirmation for a few hours.

The program never follows such redirects or clicks anything itself, and it
only ever opens the server URL from your settings, never a link received from
the network.

### Log

Open the log from the tray menu (*Open log*). It records:

- the connection settings in use
- every HTTP request and response: the request line, headers, status, response
  headers and timing
- Windows error details

Bodies are summarized, not recorded. Encrypted clip data is never written, and
of short text responses such as a proxy's error page only the first 1 KB is
kept. Clip IDs are shortened, and proxy authentication tokens are replaced by
`<redacted>`, so you can share the log when asking for help. The log never
contains clipboard content, passwords or keys. It is rotated at 1 MB
(`net-clipboard.log.1` keeps the previous part).

| Message | Meaning |
|---|---|
| no clip on the server for this username/password | Nothing sent yet, the server was restarted, or the username/password differ between the PCs. |
| server returned HTTP 407 | The proxy wants a login. Turn on *Log in to the proxy with my Windows account* in Settings. If it is already on, the proxy rejected your account; the log shows which methods it offered (`Proxy-Authenticate`). |
| HttpSendRequest: error 12007 / 12029 | Cannot resolve or reach the server or proxy. Check the proxy setting; compare with the browser. |
| Clip too large: The clip is … after compression; this PC's limit is 32.0 MB | Checked on the copier before uploading. Send fewer or smaller files, or zip them first if they compress well. |
| the server rejected the clip (…) as too large for its limit | The server's `-max-clip` is smaller than the clip. Raise it on the server. |
| cannot send "…": invalid character in name / reserved device name | A file name that Windows cannot create (e.g. from a ZIP made on another OS). Rename it. |
| the clip contains an invalid file name | The paster refuses clips with unsafe paths (`..`, drive letters, …). |
| HttpSendRequest: error 12030 or 12031 (connection aborted or reset) while sending | Often a size limit on uploads in a proxy in between. |
| cannot decrypt clip | The data was corrupted, or it was sent by a different program version. |
| the network or proxy answered instead of the net-clipboard server | See the dialog above. If confirming in the browser does not help, the proxy may block the server; the log shows its response. |
| Hotkey unavailable | Another program uses the hotkey. Choose another one in Settings. |
| Office content pastes as plain text or picture only | The copier's log lists every clipboard format it saw (`clipboard formats: …`) and what it read. Please report it with that line; the list of transferred formats may need an addition. |
| dropped "…" to stay within 32.0 MB (copier log) | The copy was too large; less important duplicate formats were left out. |

## License

MIT. See [LICENSE](LICENSE).
