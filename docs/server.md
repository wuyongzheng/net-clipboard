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
  -max-total SIZE    memory for all clips (default 512M)
  -max-entries N     number of clips (default 10000)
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

Clips are kept in memory only, one per clip ID. A new copy replaces the old
one; when `-max-total` or `-max-entries` is reached, the least recently used
clips are dropped. Restarting the server clears all clips.

## Expiration and clipboard info

By default clips have no time limit. Use a positive Go duration such as
`30m`, `24h` or `168h` for `-max-age`. The server starts a new lifetime
on each successful upload. A GET for either endpoint returns 404 as soon
as the clip expires. A background sweep removes expired entries every
minute when expiration is enabled.

Both successful reads include the deadline as Unix seconds in
`X-Net-Clipboard-Expires` when configured. Reading never extends the
lifetime. A metadata query leaves the LRU order unchanged. A full fetch
moves the clip to the front. If you run a reverse proxy, allow
`GET /v1/clip/{id}/info` and forward both `X-Net-Clipboard` headers.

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
