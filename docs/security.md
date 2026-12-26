# Security model

Clips are encrypted and authenticated (AES-256-GCM) on the copier and
decrypted on the paster. All three modes can decrypt the metadata locally.
The server and proxy do not receive the encryption key.

| | Server operator | Corporate proxy (even with HTTPS inspection) | Anyone with your credentials |
|---|---|---|---|
| Clip content | no | no | yes |
| Clip ID | yes | yes | yes |
| Sizes, times, IP addresses | yes | yes, and the server's host name | — |
| Forge a valid new clip | no (detected) | no (detected) | yes |

The paster sends only GET requests carrying the clip ID to the server.
Proxy login goes to the proxy. The [upload guard](architecture.md#upload-guard-paster-must-never-upload)
prevents the paster from sending local clipboard data. Choose **Paster**
on any machine that must never upload. **Both** allows explicit uploads.
The server shares one clip across all clients with the same clipboard key
and has no record of their local modes.

**Limits and your responsibilities**

- **Choose a long, unique clipboard key.** Anyone who knows the clip ID
  can check guesses offline. PBKDF2 slows this down. The fixed salt means
  the same key produces the same ID and encryption key on every server,
  so work spent guessing keys can be reused across servers. Two people
  who choose the same key on the same server share a clipboard.
- **Trust every machine that can send.** Any Copier or Both client with
  matching credentials can replace the shared clip. The proxy cannot scan
  encrypted clips. Windows marks received files as downloaded from the
  Internet so that applications such as Office can use Protected View.
- **Auto-paste presses Ctrl+V in the active window.** Pasting text into a
  terminal can run commands, just as with a manual paste. Auto-paste can be
  turned off in Settings.
- **A misbehaving server can withhold a clip or serve an older one of
  yours, but cannot forge one.** The notification shows when the clip was
  copied (e.g. "1 min ago"), so a stale clip is visible.
- **The server has no access control.** Anyone can upload clips under
  random IDs, which uses memory and optional disk space and can evict yours early. Anyone who knows
  your ID can also download or replace your encrypted blob. Clients reject
  unauthenticated data. Use firewall rules to limit access.

Using net-clipboard may be restricted by your employer's IT policy. Check
before using it at work.

## Metadata and local files

With [disk offloading](server.md#storage-and-eviction), the server writes
encrypted blobs to temporary storage. Released regions may contain old
ciphertext until overwritten. Unlinking a file does not securely erase its
contents. Reverse proxy logs can expose full clip IDs. See the
[Apache setup](server.md#apache-reverse-proxy).

The clipboard information and the payload are separately encrypted.
The server sees their sizes and whether you requested information or a
full clip. It sets the expiration time independently. A server or proxy
could misreport expiration, and a clip can be replaced or evicted before
the advertised time.

On Windows, DPAPI protects the derived credentials. On Linux, protect
`config.ini` as carefully as your clipboard key. Its contents are sufficient
to use the clip from another machine. Keep diagnostics and `info` output
private if filenames or hostnames are sensitive.

Linux extraction rejects symlinks, invalid paths and overwrites by default.
Use `--force` only when the existing files can be replaced. Treat received
files and arbitrary bytes from `ps` as untrusted input. A terminal can
interpret control sequences in those bytes.
