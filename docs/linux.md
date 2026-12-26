# Linux command line

Download `net-clipboard-linux-amd64` or `net-clipboard-linux-arm64` from
[Releases](../../../releases/latest), verify it against `SHA256SUMS`, and install
it as `net-clipboard` on your PATH. For example, on x86-64:

```sh
install -Dm755 net-clipboard-linux-amd64 ~/.local/bin/net-clipboard
net-clipboard init
```

The CLI uses system libcurl, libcrypto, libzstd and the C++ runtime. If the
prebuilt binary is incompatible with your system, [build with
`make cli`](building.md#linux-cli). No desktop session is needed.

Run `net-clipboard init` once on each machine. Enter a mode explicitly,
then provide the same server URL and **Clipboard key** on each machine.
The key prompt hides your input. Case and spaces count, including spaces
at either end.

- `copier` enables the copy commands.
- `paster` enables the paste commands and can only issue GET requests.
- `both` enables all copy and paste commands.

Every mode supports `info`. Each process locks the configured mode before
dispatch. There is no command-line override. To switch an existing client,
edit `mode=` in the configuration file. The next invocation reads the change.

## Commands

| Command | Aliases | Purpose |
|---|---|---|
| `info` | `i` | Check the current server clip in any mode |
| `copy-file PATH...` | `copy`, `cf` | Send files or recursive directory trees |
| `paste-file [DIR]` | `paste`, `pf` | Extract into an existing directory, defaulting to the current directory |
| `copy-string [STRING]` | `cs` | Send the literal argument or read bytes from stdin |
| `paste-string` | `ps` | Write bytes or Windows plain text to stdout |

Use `--` before arguments beginning with a dash. Choose the type explicitly.
If a Windows clip includes files and plain text, you can retrieve them
independently. No operation consumes the clip. In `both` mode, a paste
reads the latest upload, even if you sent it from the same machine.

## Clipboard info

```sh
net-clipboard info
net-clipboard i -f revision
net-clipboard info --field names
net-clipboard info --json
```

The default display uses local times. Each invocation fetches only encrypted
metadata, at most 412 bytes of response body. No clipboard contents are
previewed and no files are written. Neither inspecting nor fetching a
clip extends its lifetime or changes its place in the eviction queue.

Use `--field NAME` or `-f NAME` for a newline-terminated value, or
`--json` for one JSON object containing all fields. Arrays print one value
per line with `--field`. Empty arrays produce no lines. Boolean values are
`true` and `false`. Errors go to stderr.

| Field | Meaning |
|---|---|
| `revision` | Random 32-digit hex identifier, new on each upload |
| `created_ms` | Copier timestamp in Unix milliseconds |
| `age` | Seconds since copy according to local time, minimum zero |
| `expires` | Server-reported Unix **seconds**, zero if no expiry was reported |
| `host` | Copier hostname, up to 64 UTF-8 bytes |
| `original_size` | Sum of file and format data lengths in bytes |
| `packed_size` | Packed payload length in bytes, before encryption and metadata |
| `files`, `directories` | Total counts including nested entries |
| `names` | Complete top-level names within a combined 200-byte preview budget |
| `names_truncated` | Whether any names were omitted |
| `formats`, `format_sizes` | Format labels and corresponding byte counts, in the same order |
| `has_string` | A byte string or Windows plain text is available |
| `has_files` | Files or directories are available |

```sh
revision=$(net-clipboard i -f revision) || exit $?
if [ "$revision" != "$last_revision" ]; then
    net-clipboard info
fi
```

Each request is a snapshot. Another upload can occur between a status
check and paste. Expiration is informational and eviction can happen sooner.

## Files

```sh
# Copier or Both
net-clipboard copy ./the-file.pptx
net-clipboard cf ./资料/ report.pdf

# Paster or Both
net-clipboard paste
net-clipboard pf ~/Downloads/
net-clipboard pf -f ~/Downloads/
```

File contents are unchanged. Paths are UTF-8 and follow the
[shared filename rules](protocol.md#files-and-folders). The copier skips
symbolic links and preserves empty directories.

Files go directly into the destination. Existing directories can be merged.
The CLI checks for conflicts before writing, refuses symbolic links and
requires `--force` to replace regular files. New files are private, have no
execute bits and retain their modification time and read-only status.
An I/O failure can leave partial output. Shell redirection such as
`ps > example.py` follows your shell's overwrite rules.

Here `-f` means `--force`. It replaces regular files, including read-only
ones, by removing and recreating the destination entry.

## Strings and pipelines

```sh
# Copier or Both
net-clipboard cs '你好'
net-clipboard cs < archive.tar.gz

# Paster or Both
net-clipboard ps > archive.tar.gz
```

`cs` transmits one unnamed byte string. Use stdin for binary data or to
avoid putting sensitive text in command history. Linux preserves every
byte, including NULs, line endings and empty input. Like `cat`, `ps` writes
even binary data to a terminal and adds no newline. Redirect unfamiliar
data to a file. Shell redirection can truncate a file even if the command fails.

Windows plain text arrives as UTF-8 with its original line endings.
Windows can receive a Linux string only if it is UTF-8 without embedded
NULs. Use `cf` to send a binary file to Windows.

## Configuration and diagnostics

Settings live in `$XDG_CONFIG_HOME/net-clipboard/config.ini`, normally
`~/.config/net-clipboard/config.ini`. The directory must be mode 0700 and
the file 0600. **Keep this file private.** It contains the derived clip ID
and encryption key in hex. Anyone who copies it can read and replace clips.
The CLI never saves the clipboard key you typed. To change it, move the
configuration file aside and run `net-clipboard init` again.

Proxy settings follow libcurl (`http_proxy` lowercase only, `https_proxy`,
`all_proxy`, `no_proxy` and their uppercase forms except `HTTP_PROXY`).
There is no automatic NTLM login or redirect handling. Use `-v` for HTTP
status and byte counts on stderr. The CLI writes no log.

A terminal on stderr enables progress after 500 ms and a short completion
summary. Use `-q` or `--quiet` to suppress this feedback. Use `-v` or
`--verbose` for HTTP status and byte counts, including in scripts. Neither
option changes stdout.

| Exit code | Meaning |
|---|---|
| 0 | Success |
| 1 | Other failure, including network, configuration, authentication or filesystem errors |
| 2 | Invalid arguments |
| 3 | Clip missing or expired |
| 4 | Requested type missing |
