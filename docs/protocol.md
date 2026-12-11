# Protocol

Backward compatibility is not a goal: client and server are updated together,
and the format versions below change whenever needed.

## Key derivation (client only)

```
salt   = "net-clipboard/v1/" || UTF-8(username)
master = PBKDF2-HMAC-SHA256(UTF-8(password), salt, 600000 iterations, 32 bytes)
id     = HMAC-SHA256(master, "id")     32 bytes, sent as 64 lowercase hex chars
key    = HMAC-SHA256(master, "enc")    32 bytes, AES-256-GCM key, never sent
```

The username and password are used as typed (leading/trailing whitespace of
the username is trimmed by the settings dialog). The client stores
`DPAPI(id || key)` hex-encoded in the INI file, never the password.

PBKDF2 was chosen over Argon2/scrypt because it is built into Windows CNG,
avoiding any third-party code.

## HTTP API

| Request | Response |
|---|---|
| `GET /` | `200`, a small HTML page "net-clipboard server is reachable" (for browsers: connectivity checks and proxy confirmations) |
| `PUT /v1/clip/{id}` with the blob as body | `204`; `400` bad ID or empty body; `413` larger than `-max-clip` |
| `GET /v1/clip/{id}` | `200` with the blob (`Cache-Control: no-store`); `404` if none |
| other methods on `/v1/clip/{id}` | `405` |

Every response of the server, errors included, carries the header
`X-Net-Clipboard: 1`. The server never redirects. The client turns off
automatic redirects and treats any response without the header as coming
from something in between: a proxy's redirect, warning, login or block page,
or its error pages. It reports that as *interception*. The one exception is
`407`, which is the proxy's own authentication request. Nothing about any
particular proxy is hard-coded.

`{id}` must be exactly 64 lowercase hex characters. The server URL configured
in the client may contain a path prefix; the client appends `/v1/clip/{id}`.

There is no authentication: knowing the ID is the capability to read or
replace the clip, and the ID is as hard to guess as the password.

## Blob (what the server stores)

```
offset  size  field
0       4     magic "NCB1"
4       12    random nonce
16      n     AES-256-GCM ciphertext of the payload
16+n    16    GCM tag
```

Additional authenticated data: `"NCB1" || id` (binary, 36 bytes). A blob
therefore only decrypts under the ID it was uploaded to.

## Payload (plaintext inside the blob)

All integers little-endian. `str` = `u16 length` + UTF-8 bytes.

```
4     magic "NCP1"
u64   created, Unix time in milliseconds (copier's clock)
str   copier host name
u32   entry count
then per entry:
  u8    kind      1 = clipboard format (others are skipped by the reader)
  str   name      clipboard format name
  u32   length
  bytes data
```

Clipboard format entries in v1, in the source clipboard's order:

| name | data |
|---|---|
| `CF_UNICODETEXT` | UTF-16LE text including the terminating NUL |
| `HTML Format` | the Windows CF_HTML bytes (UTF-8 with offset header), NUL-terminated |
| `Rich Text Format` | RTF bytes, NUL-terminated |
| `PNG` | PNG file bytes; the copier converts CF_DIB to PNG if no PNG is offered |

The paster sets `CF_UNICODETEXT`, `HTML Format`, `Rich Text Format`, and for
`PNG` both `PNG` and a 24-bit `CF_DIB` (transparency composited on white).
Windows synthesizes `CF_TEXT`, `CF_BITMAP`, `CF_DIBV5` etc. from these.

v2 plans another entry kind for files and directories.
