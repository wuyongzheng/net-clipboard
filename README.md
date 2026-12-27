# net-clipboard

Share an encrypted clipboard between Windows and headless Linux machines
through a public or self-hosted server. Choose a mode on each machine during setup.

| Mode | Send | Fetch | Clipboard info |
|---|---|---|---|
| **Copier** | Yes | No | Yes |
| **Paster** | No | Yes | Yes |
| **Both** | Yes | Yes | Yes |

For one-way transfers, use a Copier and a Paster. The Paster enforces its
upload restriction at the network layer. For two-way transfers, choose
Both on each machine. All three modes can share a clipboard.

Windows supports hotkeys, text, images, rich Office formats, files and
folders. Linux supports named files and directories, plain text and binary
pipelines. Both clients can check what's available without downloading the
payload.

The server holds one encrypted clip per clip ID. The latest
successful upload wins. You can fetch a clip repeatedly, including one you
sent yourself. Transfers happen only when you request them.

## Quick start

Download the appropriate files from [Releases](../../releases/latest).
Use `SHA256SUMS` to verify them or [build from source](docs/building.md).

### Start the server

On Linux, run this command to start the server on HTTP port 8080.

```sh
net-clipboard-server -http :8080
```

Use `http://HOST:8080` on each client, replacing `HOST` with the server's
hostname or IP address. See [server setup](docs/server.md) for more options.

Alternatively, you can use my free public server at
`https://www.wuyongzheng.com/netclip/` without registering. Clips are limited
to 32 MiB and expire after 24 hours. Older clips may be evicted earlier
when storage is full.

### Configure the clients

Choose a long, unique **Clipboard key**. Enter the same server URL and key
on each machine. The server needs no account setup.

#### Windows 10 or later

Run `net-clipboard.exe` in a writable folder and fill in Settings.

- To send, copy normally and press **Ctrl+Alt+Shift+C**.
- To fetch, focus the target and press **Ctrl+Alt+Shift+V**.
- In any mode, choose **Clipboard info** in the tray menu to see
  the current clip's age, source, size, formats and filenames.

See the [Windows guide](docs/windows.md) for proxy settings, supported
formats, staging and automatic paste.

#### Linux command line

Run `net-clipboard init` once. The CLI stores settings in
`~/.config/net-clipboard/config.ini` by default.

```sh
# Copier or Both
net-clipboard copy ./the-file.pptx

# Paster or Both
net-clipboard info
net-clipboard paste ~/Downloads/
```

For an unnamed stream, send with `net-clipboard cs` and receive with
`net-clipboard ps`. For example, pipe text into `cs` and
redirect `ps` into a file. For scripts, try `net-clipboard i -f revision`
or `net-clipboard info --json`.

See the [Linux guide](docs/linux.md) for installation, binary transfer,
all commands, info fields and exit codes.

## Security and limits

Clients encrypt and authenticate contents and metadata. The server sees
clip IDs, sizes and timing. It has no access control. Protect the
client configuration and trust the sending machines before
pasting. Check your organization's policy before use.

The default server limit is 32 MiB per encrypted clip. Clients allow
256 MiB before compression. See the [security model](docs/security.md)
and [troubleshooting guide](docs/troubleshooting.md).

## Developer documentation

- [Architecture and upload guard](docs/architecture.md)
- [Protocol and filename rules](docs/protocol.md)
- [Building, testing and releases](docs/building.md)

## License

[MIT](LICENSE). The Windows executable includes Zstandard under the BSD
option. See [third-party notices](THIRD-PARTY-NOTICES.txt).
