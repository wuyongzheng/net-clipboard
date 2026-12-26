# Troubleshooting

## Check the current clip

Use `net-clipboard info` on Linux or **Clipboard info** in the Windows tray
menu. This checks the server response and authenticates the metadata without
downloading the payload. A missing clip may have expired, been evicted or
been lost on restart. Check the server URL and clipboard key, then copy
again. When a reverse proxy is involved, check that the `/info` suffix
and custom headers pass through.

## Upgrading the clients

Clients that ask for a single clipboard key reject configurations containing
`username` and exit without changing the file. Upgrade all clients sharing
the clipboard. A server from 0.4 through 0.6 can stay in place.

1. Move the entire old configuration file aside. Keep it private because
   it contains the old derived credentials. Removing just the username
   would leave those credentials in use.
2. On Windows, the file is `net-clipboard.ini` beside the executable.
   Restart the program after moving it. On Linux, the file is
   `$XDG_CONFIG_HOME/net-clipboard/config.ini` (normally
   `~/.config/net-clipboard/config.ini`). Run `net-clipboard init` again.
3. Choose the appropriate mode on each machine. Use the same server URL
   and new clipboard key, then send a fresh clip. Changing the key selects
   a different clip ID and leaves the old encrypted clip on the server
   until expiry, eviction or restart.

## "Cannot reach the net-clipboard server" dialog

Windows received a response without the server's `X-Net-Clipboard` header.
The dialog shows the HTTP status and, for redirects, the destination
when available. The client never follows redirects.

1. Choose **Open in browser** to visit the configured server URL. Confirm
   access if prompted, then retry the operation.
2. Choose **Settings** to check the server URL. If HTTP redirects to HTTPS
   on the same host, try the HTTPS URL suggested in the dialog.
3. If you use a path such as `/netclip/`, check the
   [reverse proxy configuration](server.md#apache-reverse-proxy). The browser's reachability
   page can work even when API requests are redirected.

## Size limits

A clip may be at most 32 MB after compression (the server's default
`-max-clip` is the same; a server with a smaller limit refuses larger clips),
and files at most 256 MB before compression. Symbolic links and junctions
inside copied folders are skipped. Whole Outlook messages (as `.msg` files)
cannot be sent; save them as files first.

## Log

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

## Messages

| Message | Meaning |
|---|---|
| no clip found for this clipboard key | No clip is available, or the clients use different server URLs or clipboard keys. |
| server returned HTTP 407 | The proxy wants a login. Turn on *Log in to the proxy with my Windows account* in Settings. If it is already on, the proxy rejected your account; the log shows which methods it offered (`Proxy-Authenticate`). |
| HttpSendRequest: error 12007 / 12029 | Cannot resolve or reach the server or proxy. Check the proxy setting; compare with the browser. |
| packed clip exceeds 32 MB | Checked on the copier before uploading. Send fewer or smaller files, or zip them first if they compress well. |
| the server rejected the clip (…) as too large for its limit | The server's `-max-clip` is smaller than the clip. Raise it on the server. |
| cannot send "…": invalid character in name / reserved device name | A file name that Windows cannot create (e.g. from a ZIP made on another OS). Rename it. |
| the clip contains an invalid file name | The paster refuses clips with unsafe paths (`..`, drive letters, …). |
| HttpSendRequest: error 12030 or 12031 (connection aborted or reset) while sending | Often a size limit on uploads in a proxy in between. |
| cannot decrypt clip | The data was corrupted, or it was sent by a different program version. |
| the network or proxy answered instead of the net-clipboard server | See [the dialog above](#cannot-reach-the-net-clipboard-server-dialog). If confirming in the browser does not help, the proxy may block the server; the log shows its response. |
| Hotkey unavailable | Another program uses the hotkey. Choose another one in Settings. The other shortcut in Both mode still works. |
| Hotkey conflict | Open Settings and choose distinct shortcuts. In Paster and Both modes, leave Ctrl+V free for pasting. |
| Office content pastes as plain text or picture only | The copier's log lists every clipboard format it saw (`clipboard formats: …`) and what it read. Please report it with that line; the list of transferred formats may need an addition. |
| dropped "…" to stay within 32.0 MB (copier log) | The copy was too large; less important duplicate formats were left out. |
