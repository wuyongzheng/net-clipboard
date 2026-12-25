# net-clipboard

One-way clipboard transfer between Windows and headless Linux machines
through a small server you run. Either end can use the Windows tray app or
the [Linux command line](#linux-command-line).

**Upgrading from 0.2.x** — update both clients and copy again. Version 0.3.0
uses a new payload format with Zstandard. The server API and keys are unchanged.

On Windows:

| Copier | Paster |
|---|---|
| ![Copier tray menu](docs/images/tray-copier.png) | ![Paster tray menu](docs/images/tray-paster.png) |

- **Copier**: press a hotkey to send the current clipboard to the
  server.
- **Paster**: press a hotkey to fetch it from the server, put
  it on the clipboard and paste it (Ctrl+V) into the active window.

Both Windows PCs run the same `net-clipboard.exe`; the mode is chosen on first start.
A paster never uploads anything: it has no upload command, and the network
layer refuses every request other than GET in paster mode.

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
- **Portable Windows client.** The single `.exe` includes its runtime and
  compression library. The headless CLI links to Linux system libraries.
  The Go server is a static binary.

## How it works

```mermaid
flowchart LR
  subgraph home["Internet"]
    C["Internet PC<br/>net-clipboard (copier)"]
  end
  S[("net-clipboard server<br/>(yours)<br/>encrypted clips")]
  subgraph corp["Corporate network"]
    X["HTTP proxy<br/>NTLM login, HTTPS inspection"]
    P["Corporate PC<br/>net-clipboard (paster)"]
  end
  C -- "① hotkey: upload encrypted clip (PUT)" --> S
  S -- "② hotkey: download (GET only)" --> X --> P
```

1. On the Internet PC you copy something and press the copier's hotkey. The
   clipboard is encrypted and uploaded to your server, replacing the previous
   clip.
2. On the corporate PC you press the paster's hotkey. It downloads the clip
   through the company's proxy, decrypts it, puts it on the clipboard and
   presses Ctrl+V.

Both PCs use the same username and password; the encryption key derived
from them never leaves the PCs. Details are in
[docs/architecture.md](docs/architecture.md) and
[docs/protocol.md](docs/protocol.md).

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

Download `net-clipboard-server-linux-amd64` (or `-arm64`) from
[Releases](../../releases/latest). It is a single static binary. Run it with
your TLS certificate:

```
net-clipboard-server -https :443 -cert fullchain.pem -key privkey.pem
```

or, without a certificate, over plain HTTP on port 8080:

```
net-clipboard-server -http :8080
```

Clips stay end-to-end encrypted either way, but over plain HTTP the clip ID
and the server's responses are visible on the network.

Check from a browser: `https://clip.example.com/` (or
`http://clip.example.com:8080/`) should show "net-clipboard server is
reachable". All options and a systemd example with
Let's Encrypt are in [docs/server.md](docs/server.md).

## Linux command line

Download `net-clipboard-linux-amd64` or `net-clipboard-linux-arm64` from
[Releases](../../releases/latest), verify it against `SHA256SUMS`, and install
it as `net-clipboard` on your PATH. For example, on x86-64:

```sh
install -Dm755 net-clipboard-linux-amd64 ~/.local/bin/net-clipboard
net-clipboard init
```

The CLI uses system libcurl, libcrypto, libzstd and the C++ runtime. If the
prebuilt binary is incompatible with your system, [build with
`make cli`](docs/building.md#linux-cli). No desktop session is needed.

Run `init` once on each Linux machine. Choose **paster** (default) or
**copier** and enter the server URL, username and password. Use matching
credentials at both ends. The role is fixed at setup. There is no command-line
override and a paster can only GET from the server.

On the copier:

```sh
net-clipboard copy ./the-file.pptx
net-clipboard cf ./资料/ report.pdf
net-clipboard cs '你好'
cat example.py | net-clipboard cs
```

On the paster:

```sh
net-clipboard paste                # extract files into the current directory
net-clipboard pf ~/Downloads/      # existing destination directory
net-clipboard pf -f ~/Downloads/   # replace existing regular files
net-clipboard ps                   # print plain text
net-clipboard ps > example.py
```

| Command | Aliases | Input or output |
|---|---|---|
| `copy-file PATH...` | `copy`, `cf` | Regular files and recursive directories, skipping symbolic links |
| `paste-file [-f\|--force] [DIR]` | `paste`, `pf` | Files and directories, retaining their top-level names |
| `copy-string [TEXT]` | `cs` | Literal UTF-8 text or stdin when omitted |
| `paste-string` | `ps` | UTF-8 plain text to stdout with no added newline |

Each command selects exactly one type. If a Windows clip has both, use either
paste command. An absent type is an error. Text converts LF to CRLF on upload
and CRLF to LF on output. File bytes are unchanged. Paths use UTF-8 and
must satisfy the [shared filename rules](docs/protocol.md#files-and-folders).
Use `--` before arguments beginning with a dash. Prefer stdin for sensitive
text since arguments may be visible in shell history or process listings.

Files go directly into the destination. Existing directories can be merged.
The CLI checks for conflicts before writing, refuses symbolic links and
requires `--force` to replace regular files. New files are private, have no
execute bits and retain their modification time and read-only status.
An I/O failure can leave partial output. Shell redirection such as
`ps > example.py` follows your shell's overwrite rules.

Settings live in `$XDG_CONFIG_HOME/net-clipboard/config.ini`, normally
`~/.config/net-clipboard/config.ini`. The directory must be mode 0700 and
the file 0600. **Keep this file private.** It contains the derived clip ID
and encryption key in hex. Anyone who copies it can read and replace clips.
The password is never saved. To change credentials, remove the old config
and run `init` again.

Proxy settings follow libcurl (`http_proxy` lowercase only, `https_proxy`,
`all_proxy`, `no_proxy` and their uppercase forms except `HTTP_PROXY`).
There is no automatic NTLM login or redirect handling. Use `-v` for HTTP
status and byte counts on stderr. The CLI writes no log. Exit status is zero
on success and nonzero on failure.

## Client setup (Windows 10 or later)

1. Download `net-clipboard.exe` from [Releases](../../releases/latest), or
   build it (see [docs/building.md](docs/building.md)). The release files
   are listed with their SHA-256 in `SHA256SUMS`. The exe is not code-signed,
   so Windows SmartScreen may warn on first start (*More info* → *Run
   anyway*).
   Put it in a folder you can write to, e.g.
   `%LOCALAPPDATA%\net-clipboard`. Settings (`net-clipboard.ini`) and the log
   (`net-clipboard.log`) are kept next to the exe.
2. Run it. On first start the settings dialog appears:

   ![Settings dialog](docs/images/settings.png)

   - **Mode**: *Copier* on the Internet PC, *Paster* on the corporate PC.
     Choose carefully; afterwards the mode can only be changed by editing
     `mode=` in `net-clipboard.ini` and restarting the program.
   - **Server URL**: e.g. `http://clip.example.com:8080` (or `https://host:8443`,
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

## Windows usage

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

**Files.** Received files are written to `%TEMP%\net-clipboard\` and put on
the clipboard as a file copy, so Ctrl+V works as with local files. They stay
there until the next fetch, so you can paste them several times; the next
fetch, restarting the program, or shutting down or logging off Windows
deletes them. They are marked as
downloaded from the Internet: Office opens them in Protected View, and
Windows warns before running a program.

A clip may be at most 32 MB after compression (see
[size limits](docs/troubleshooting.md#size-limits)).

The program does not paste if you switch to a different window while it is
fetching; the content is still on the clipboard. Windows does not let it
type into programs running as administrator; press Ctrl+V yourself there.
Terminals that paste with Ctrl+Shift+V also need a manual paste.

## Troubleshooting

If a "Cannot reach the net-clipboard server" dialog appears, the company
proxy wants you to confirm or log in first: click **Open in browser**,
confirm the proxy's page, then press the hotkey again.

For anything else, open the log from the tray menu (*Open log*). It contains
no clipboard content, passwords or keys, so you can share it when asking for
help. Common messages and their meaning are listed in
[docs/troubleshooting.md](docs/troubleshooting.md).

## License

MIT. See [LICENSE](LICENSE). The Windows client also incorporates Zstandard
under the BSD option. See [third-party notices](THIRD-PARTY-NOTICES.txt).
