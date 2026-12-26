# Server

The server is a single static Linux binary,
`net-clipboard-server-linux-amd64` (or `-arm64`), from
[Releases](../../../releases/latest), or built from source (see
[building.md](building.md)).

## Options

```
net-clipboard-server [options]

  -http ADDR         plain HTTP listen address, e.g. :8080
  -https ADDR        HTTPS listen address, e.g. :443 (needs -cert and -key)
  -cert FILE         certificate chain, e.g. /etc/letsencrypt/live/HOST/fullchain.pem
  -key FILE          private key, e.g. /etc/letsencrypt/live/HOST/privkey.pem
  -max-clip SIZE     largest accepted clip (default 32M)
  -max-memory SIZE   resident clip data (defaults to -max-total)
  -max-total SIZE    combined clip data in memory and on disk (default 512M)
  -offload-dir DIR   existing directory for temporary disk storage
  -max-entries N     number of clips, 1 to 100000 (default 10000)
  -max-age DURATION  lifetime from upload, e.g. 24h (default 0, indefinite)
  -version           print version
```

At least one of `-http` and `-https` is required; both may be used at once.

Examples:

```
# HTTPS with a 24-hour lifetime
net-clipboard-server -https :443 -cert fullchain.pem -key privkey.pem -max-age 24h

# plain HTTP only, on port 8080 (client server URL: http://HOST:8080)
net-clipboard-server -http :8080

# both
net-clipboard-server -http :8080 -https :443 -cert fullchain.pem -key privkey.pem
```

Over plain HTTP, clips are still end-to-end encrypted, but the clip ID, sizes
and timing are visible to anyone on the path, and a proxy can modify
responses (the client detects a modified clip and refuses it).

The server logs one line per request to stderr (no clip content, and only the
first 8 characters of the clip ID).

## Apache reverse proxy

For an existing Apache HTTPS site, start the Go server on loopback only.
Apache handles TLS and certificate renewal.

```sh
net-clipboard-server -http 127.0.0.1:8080
```

With `mod_proxy` and `mod_proxy_http` enabled, put these directives in the
HTTPS virtual host, before any broader proxy mapping.

```apache
ProxyPass        "/netclip/" "http://127.0.0.1:8080/"
ProxyPassReverse "/netclip/" "http://127.0.0.1:8080/"
```

Set both clients' server URL to `https://example.com/netclip/`. Keep the
trailing slash for the Windows browser check. That URL should show the
reachability page. Apache strips `/netclip/` so the backend receives
`/v1/clip/{id}` and `/v1/clip/{id}/info` at its usual paths. Clients never
follow redirects, so use HTTPS directly even if port 80 redirects to 443.

Allow GET and PUT, including uploads up to the configured clip limit.
Keep `ProxyErrorOverride Off` (the default) and pass through
`X-Net-Clipboard` on errors as well as successes, and
`X-Net-Clipboard-Expires` when present.

**Protect clip IDs in Apache logs.** Standard request logs include the
full path. Exclude these requests from every access log that records URLs,
or use a format without request paths. For example, adapt the existing
`CustomLog` directive in the virtual host, keeping your log destination and
format. Adding a second log leaves the original logging in effect.

```apache
SetEnvIf Request_URI "^/netclip/" netclip_request
CustomLog logs/access_log combined env=!netclip_request
```

See Apache's [ProxyPass](https://httpd.apache.org/docs/2.4/mod/mod_proxy.html#proxypass)
and [conditional logging](https://httpd.apache.org/docs/2.4/logs.html#conditional)
documentation.

## Storage and eviction

The server keeps one clip per ID. A successful upload replaces that ID's
previous clip and becomes the newest. Eviction always removes the oldest
upload first (FIFO), even in memory-only mode. Downloads and info queries
leave the order unchanged. Restarting the server clears everything.

Sizes are positive byte counts with optional binary K, M or G suffixes.
The server requires `-max-clip <= -max-memory <= -max-total`. By default
all clips stay in memory. To move older clips to disk, set a smaller
`-max-memory` and specify an existing writable `-offload-dir` on a local
disk. A RAM-backed directory would consume memory.

```sh
net-clipboard-server -http 127.0.0.1:8080 -max-memory 128M -max-total 4G \
    -offload-dir /var/cache/net-clipboard -max-age 24h
```

This keeps up to 128 MiB of recent blobs in memory and up to 4 GiB of
live blobs overall. The server stores older encrypted blobs in one
temporary file. It unlinks the file immediately after creation, so Linux
reclaims the space when the process exits, including after a crash.
The file can grow to `-max-total`. Freed regions are reused and may still
occupy filesystem space until exit. Each blob needs one contiguous region,
so fragmentation can cause early eviction. Downloads leave disk clips on
disk. Info reads only the encrypted metadata held in memory.

An unusable offload directory fails startup. If a write fails at runtime,
the server logs a warning, drops the older clip it tried to offload and
accepts the new upload. Each subsequent offload tries again. A disk read
error returns HTTP 500 and removes the unreadable clip.

### Budgeting RAM

`-max-memory` covers resident blob bytes. Allow **about 1 KiB per entry**
for the index, queues, encrypted metadata and disk space bookkeeping.
Entries are allocated on demand. These estimates assume enough total
storage to reach the entry limit.

| `-max-entries` | Estimated extra memory when full |
|---:|---:|
| 1,000 | 1 MiB |
| 10,000 (default) | 9.8 MiB |
| 50,000 | 49 MiB |
| 100,000 (maximum) | 98 MiB |

Startup logs the estimate using the smaller of `-max-entries` and
`-max-total` divided by 66, the smallest accepted blob in bytes. It warns
above 10,000 entries because large free lists can slow allocation, and
whenever the estimate exceeds `-max-memory`. Values above 100,000 are
rejected.

Leave additional RAM for Go, HTTP and concurrent transfers. Each active
upload or disk download may buffer a whole clip. For example, with
`-max-memory 128M -max-entries 100000`, budget about 226 MiB before
these additional costs. There is no hard process memory cap.

## Expiration and clipboard info

By default clips have no time limit. Use a positive Go duration such as
`30m`, `24h` or `168h` for `-max-age`. The server starts a new lifetime
on each successful upload. A GET for either endpoint returns 404 as soon
as the clip expires. A background sweep removes expired entries every
minute when expiration is enabled.

Both successful reads include the deadline as Unix seconds in
`X-Net-Clipboard-Expires` when configured. Reading never extends the
lifetime. Both reads leave the upload order unchanged.

## Example: systemd behind Apache

Use the following `[Service]` section with the unit below when Apache
handles HTTPS. systemd creates the writable cache directory for the
dynamic service user.

```ini
[Service]
DynamicUser=yes
CacheDirectory=net-clipboard
ExecStart=/usr/local/bin/net-clipboard-server -http 127.0.0.1:8080 -max-memory 128M -max-total 4G -offload-dir /var/cache/net-clipboard
Restart=on-failure
```

## Example: systemd with Let's Encrypt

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
