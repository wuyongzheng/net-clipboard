# net-clipboard

Send clipboard data one way between Windows and headless Linux machines
through a small server you run. A **copier** sends the current clip. A
**paster** can only download. The clients enforce that restriction at the
network layer.

```mermaid
flowchart LR
  C["Copier"] -->|PUT encrypted clip| S["Your server"]
  P["Paster"] -->|GET only| S
  S -->|Encrypted clip or info| P
```

Windows supports hotkeys, text, images, rich Office formats, files and
folders. Linux supports named files and directories, plain text and binary
pipelines. Both clients can check what's available without downloading the
payload.

The server holds one encrypted clip per account in memory. Each upload
replaces the previous clip. A clip can be fetched multiple times.

**Upgrading to 0.4.0** — upgrade the server and both clients together,
then copy again. The new encrypted metadata and byte strings change the
wire format. Existing credentials still work.

## Quick start

Download the appropriate files from [Releases](../../releases/latest).
Use `SHA256SUMS` to verify them or [build from source](docs/building.md).

### Start the server

Run the Linux amd64 or arm64 server with a TLS certificate. This example
expires clips 24 hours after upload.

```sh
net-clipboard-server -https :443 -cert fullchain.pem -key privkey.pem -max-age 24h
```

Omit `-max-age` for indefinite retention subject to memory limits and
server restarts. For a local test, use `net-clipboard-server -http :8080`.
See [server setup](docs/server.md) for deployment and limits.

### Configure both ends

Choose a copier and a paster. Use the same server URL, username and strong
password on both. The server needs no account setup. Either end can run
Windows or Linux.

#### Windows 10 or later

Run `net-clipboard.exe` in a writable folder and fill in Settings.

- On the copier, copy normally and press **Ctrl+Alt+Shift+C** to send.
- On the paster, focus the target and press **Ctrl+Alt+Shift+V**.
- On either machine, choose **Clipboard info** in the tray menu to see
  the current clip's age, source, size, formats and filenames.

See the [Windows guide](docs/windows.md) for proxy settings, supported
formats, staging and automatic paste.

#### Linux command line

Run `net-clipboard init` once. The CLI stores settings in
`~/.config/net-clipboard/config.ini` by default.

```sh
# Copier
net-clipboard copy ./the-file.pptx

# Paster
net-clipboard info
net-clipboard paste ~/Downloads/
```

For an unnamed stream, use `net-clipboard cs` on the copier and
`net-clipboard ps` on the paster. For example, pipe text into `cs` and
redirect `ps` into a file. For scripts, try `net-clipboard i -f revision`
or `net-clipboard info --json`.

See the [Linux guide](docs/linux.md) for installation, binary transfer,
all commands, info fields and exit codes.

## Security and limits

Clients encrypt and authenticate contents and metadata. The server sees
clip IDs, sizes and timing. It has no access control. Use a long random
password, protect the client configuration and trust the copier before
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
