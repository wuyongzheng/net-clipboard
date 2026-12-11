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
| `PUT /v1/clip/{id}` with the blob as body | `204`; `400` bad ID or empty body; `413` larger than `-max-clip` (the server reads and discards up to 1 GB of an oversized body first, so the client receives the 413 instead of a connection reset) |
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
4     magic "NCP3"
u8    compression   0 = stored, 1 = LZNT1 (RtlCompressBuffer)
u32   body size before compression (at most 256 MB)
then the body, compressed or not:
  u64   created, Unix time in milliseconds (copier's clock)
  str   copier host name
  u32   entry count
  then per entry:
    u8    kind      1 = clipboard format, 2 = file, 3 = folder
                    (unknown kinds are skipped by the reader)
    str   name      clipboard format name, or the relative path of the file/folder
    u64   mtime     files: last write time as a FILETIME value (0 = unknown)
    u32   attrs     files: 1 (FILE_ATTRIBUTE_READONLY) or 0
    u32   length
    bytes data      file contents; empty for folders
```

The copier compresses the body and keeps the result only if it is smaller.
LZNT1 is used because it is built into ntdll on every Windows version and
works under wine. The better Compression API (cabinet.dll) is not
implemented in wine, so it could not be tested.

If the packed payload would exceed 32 MB (the server's default `-max-clip`),
the copier drops clipboard formats with the lowest priority first, and logs
what it dropped. Files and folders are never dropped: if they do not fit, the
send fails and the error states the size after compression and the limit.

Client and server limits are independent; the client does not learn the
server's. A clip within the client's limit but over the server's is refused
with `413`, which the client reports as such, naming `-max-clip`. Either side
refuses an uncompressed body over 256 MB.

## Clipboard formats

Entries are in the source clipboard's order, which is its order of
preference. Only these formats are transferred (`client/src/formats.cpp`):

| name | priority | data |
|---|---|---|
| `CF_UNICODETEXT` | 100 | UTF-16LE text including the terminating NUL |
| `PowerPoint 14.0 Slides Package` | 95 | PowerPoint slides: a self-contained presentation package |
| `Art::GVML ClipFormat` | 90 | Office drawing objects (shapes, charts, SmartArt from PowerPoint, Word, Excel): a self-contained DrawingML package |
| `Biff12` | 90 | Excel cells (values, formulas, formatting) |
| `Rich Text Format` | 80 | RTF bytes, NUL-terminated (Word keeps formatting and pictures through this) |
| `HTML Format` | 80 | the Windows CF_HTML bytes (UTF-8 with offset header), NUL-terminated |
| `PNG` | 60 | PNG file bytes; the copier converts CF_DIB to PNG if no PNG is offered |
| `XML Spreadsheet` | 40 | Excel cells as XML, the fallback between Excel versions |
| `CF_ENHMETAFILE` | 30 | enhanced metafile (vector picture), as `GetEnhMetaFileBits()` bytes |

The paster puts every entry on the clipboard as plain data (an EMF is
recreated with `SetEnhMetaFileBits()`). For `PNG` it sets both `PNG` and a
24-bit `CF_DIB`, with transparency composited on white. Windows synthesizes
`CF_TEXT`, `CF_BITMAP`, `CF_DIBV5`, `CF_METAFILEPICT` etc. from these. OLE
clients such as Office read plain clipboard data through OLE, which converts
it to the stream or storage medium they ask for.

The receiving app chooses the format it prefers and offers its usual paste
options: PowerPoint's *Use Destination Theme*, *Keep Source Formatting* and
*Picture*, and the equivalents in Word and Excel. The result should be the
same as pasting between two separate instances of the app on one PC.

**Not transferred:** formats that refer back to the source process or file
cannot work on another PC. That covers `Embed Source`, `Link Source`,
`Link`, `ObjectLink`, `Object Descriptor`, `Ole Private Data`, `DataObject`,
the `PowerPoint 12.0 Internal ...` formats, and the like. As a result,
*Paste Special* as an embedded or linked object (e.g. "Microsoft Excel
Worksheet Object") is not available on the paster.

The list was chosen without testing on real Office. The copier logs each
format it reads, with size and time, and the names of all formats it saw, so
the list can be adjusted from a log.

## Files and folders

**Copier.** If the clipboard holds `CF_HDROP` (files copied in Explorer), the
copier sends those files. Folders are sent recursively, and an entry is sent
for every folder, so empty folders survive. Directory symlinks and
junctions are not followed and are logged as skipped. Other reparse points,
such as OneDrive placeholders, are read like normal files.

Without `CF_HDROP`, the copier looks for virtual files: `FileGroupDescriptorW`
(or `FileGroupDescriptor`) plus `FileContents`, read through
`OleGetClipboard()`. Outlook attachments and files inside a ZIP folder in
Explorer arrive this way. Contents are accepted as `HGLOBAL` or `IStream`. An
item offered only as `IStorage` is skipped and logged; that is how Outlook
offers whole messages as `.msg` files.

Each file or folder becomes one entry. Its name is the path relative to the
copied item's parent, with `/` as the separator, e.g. `Project/src/a.c`.
Formats are still read as usual, so text, images etc. on the same clipboard
travel along.

**Names.** Both sides require every path component to be a valid Windows
name:
- not empty, `.` or `..`;
- at most 255 characters;
- no control characters or `<>:"\|?*`;
- not ending in a space or dot;
- not a device name (`CON`, `PRN`, `AUX`, `NUL`, `COM0`–`COM9`,
  `LPT0`–`LPT9`, with or without an extension).

This excludes absolute paths, drive letters and `..` traversal. The copier
refuses to send such a name, and the paster refuses the whole clip if it
contains one.

**Paster.**
1. Deletes everything below `%TEMP%\net-clipboard\`, which holds earlier
   fetches. It also does this at startup and on fetches without files.
2. Writes the entries to a new folder `%TEMP%\net-clipboard\<yyyymmdd-hhmmss>\`.
   Paths may be longer than `MAX_PATH`; `\\?\` paths are used.
3. For each file:
   - sets the last write time;
   - writes a `Zone.Identifier` stream with `ZoneId=3`, the mark Windows uses
     for files downloaded from the Internet, so that Office opens them in
     Protected View and SmartScreen warns before running them;
   - sets the read-only attribute if the source had it.
4. Puts the top-level items on the clipboard as `CF_HDROP`, together with
   `Preferred DropEffect` = `DROPEFFECT_COPY` and the transferred clipboard
   formats. To other applications this looks exactly like a file copy in
   Explorer: Ctrl+V in Explorer copies the files, and Outlook, Teams etc.
   attach them.
