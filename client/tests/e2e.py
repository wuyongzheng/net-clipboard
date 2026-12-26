"""Exercise the real CLI against a local server, optionally with Windows peers."""
import http.client
import json
import re
import os
from pathlib import Path, PureWindowsPath
import socket
import stat
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack

build = Path(os.environ.get("BUILD_DIR", "build")).resolve()
addr = "127.0.0.1:" + sys.argv[1]
intercept = "127.0.0.1:" + sys.argv[2]
wine = sys.argv[3] if len(sys.argv) > 3 else None
env = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
env["LC_ALL"] = "C"


def start(stack, cmd, address, log):
    proc = stack.enter_context(subprocess.Popen(cmd, stderr=log))
    stack.callback(proc.terminate)
    for _ in range(100):
        assert proc.poll() is None, "test server exited"
        try:
            with socket.create_connection(("127.0.0.1", int(address.split(":")[1])), timeout=1):
                return
        except OSError:
            time.sleep(.05)
    raise RuntimeError("test server did not start")


def cli(role, *args, data=b"", error=None, extra=None, cwd=None, status=None, info_size=False,
        stdout=subprocess.PIPE):
    settings = dict(env, XDG_CONFIG_HOME=str(root / role))
    settings.update(extra or {})
    p = subprocess.run([build / "net-clipboard", *args], input=data, stdout=stdout, stderr=subprocess.PIPE,
                       cwd=cwd or root, env=settings, timeout=30)
    assert b"Sanitizer" not in p.stderr and b"runtime error:" not in p.stderr, p.stderr
    assert (p.returncode != 0) == bool(error), (args[0], p.returncode, p.stderr)
    assert b"p\xc3\xa4ssword" not in p.stderr
    if status is not None:
        assert p.returncode == status, (p.returncode, p.stderr)
    if info_size:
        n = int(re.search(rb"GET 200, (\d+) bytes", p.stderr).group(1))
        assert 28 < n <= 412
        print(f"Encrypted info response: {n} bytes")
    if error:
        assert error in p.stderr and not p.stdout, (args[0], p.stderr)
    return p.stdout


def windows(*args):
    subprocess.run([wine, build / "tests.exe", *args], check=True, timeout=100)


with ExitStack() as stack:
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    log = stack.enter_context((build / "e2e-server.log").open("w"))
    # Two independent incompressible uploads fit individually in RAM but
    # force the first to disk. Restarting must lose both.
    server_cmd = [build / "net-clipboard-server", "-http", addr]
    offload = root / "offload"
    offload.mkdir()
    with ExitStack() as disk:
        start(disk, server_cmd + ["-max-clip", "2K", "-max-memory", "2K", "-max-total", "4K",
                                  "-offload-dir", offload, "-max-entries", "10001"], addr, log)
        data = os.urandom(1280)
        for role in ("first", "second"):
            cli(role, "init", data=f"both\nhttp://{addr}\n{role}\n".encode())
            cli(role, "cs", data=data if role == "first" else os.urandom(1280))
        assert cli("first", "i", "-f", "revision")
        assert cli("first", "ps") == data
        assert not list(offload.iterdir())
    startup = (build / "e2e-server.log").read_text()
    assert "warning: -max-entries 10001" in startup
    assert "warning: estimated bookkeeping (62 KiB) exceeds -max-memory" in startup
    start(stack, server_cmd + ["-max-age", "24h"], addr, log)
    cli("first", "ps", error=b"no clip", status=3)
    cli("second", "ps", error=b"no clip", status=3)
    start(stack, [sys.executable, "-I", "client/tests/intercept_server.py", sys.argv[2], sys.argv[1]], intercept, log)
    browser = http.client.HTTPConnection(intercept, timeout=5)
    browser.request("GET", "/netclip/")
    response = browser.getresponse()
    assert response.status == 200 and b"net-clipboard server is reachable" in response.read()
    browser.close()
    for choice in (b"\n", b"unknown\n"):
        cli("unconfigured", "init", data=choice, error=b"choose copier, paster or both")
        assert not (root / "unconfigured/net-clipboard/config.ini").exists()
    cli("unconfigured", "init", data=f"both\nhttp://{addr}\n\n".encode(), error=b"clipboard key required")
    prefixed = intercept + "/netclip/"
    for role in ("copier", "paster", "both"):
        server = prefixed if role == "both" else addr
        settings = f"{role}\nhttp://{server}\n 测试 pässword \n".encode()
        cli(role, "init", data=settings)
        cfg = root / role / "net-clipboard/config.ini"
        assert stat.S_IMODE(cfg.stat().st_mode) == 0o600
        assert stat.S_IMODE(cfg.parent.stat().st_mode) == 0o700
        assert "pässword" not in cfg.read_text() and "username" not in cfg.read_text()
        cli(role, "init", data=settings, error=b"already exists")
    cfg = root / "paster/net-clipboard/config.ini"
    saved = cfg.read_bytes()
    legacy = saved + b"username=old\n"
    cfg.write_bytes(legacy)
    cli("paster", "info", error=b"incompatible username configuration")
    assert cfg.read_bytes() == legacy
    cfg.write_bytes(saved)
    cfg.chmod(0o644)
    cli("paster", "ps", error=b"0600")
    cfg.chmod(0o600)
    cli("copier", "ps", error=b"paste requires")
    cli("copier", "pf", error=b"paste requires")
    cli("paster", "cf", "nonexistent", error=b"cannot upload")
    cli("paster", "copy-string", error=b"cannot upload")
    cli("paster", "ps", error=b"no clip", status=3)
    cli("paster", "info", "--json", error=b"no clip", status=3)
    cli("both", "info", error=b"no clip", status=3)
    cli("paster", "i", "-f", "unknown", error=b"valid field", status=2)
    cli("paster", "info", "--json", "-f", "files", error=b"Usage", status=2)
    for args in (("cf",), ("ps", "x"), ("cs", "a", "b"), ("pf", "a", "b"),
                 ("ps", "--json"), ("i", "--force"), ("pf", "--field", "files")):
        cli("paster", *args, error=b"Usage", status=2)
    cli("copier", "cs", "--", "-f")
    assert cli("paster", "ps") == b"-f"
    assert cli("both", "ps") == b"-f"
    raw = bytes(range(256))
    cli("both", "cs", data=raw)
    assert cli("both", "ps") == cli("paster", "ps") == raw
    assert cli("both", "i", "-f", "revision") == cli("copier", "i", "-f", "revision")
    assert cli("paster", "i", "-f", "names") == b""
    # A disk-full write through shell redirection must fail even with buffered stdout.
    with open("/dev/full", "wb") as full:
        cli("paster", "ps", stdout=full, error=b"write to stdout failed", status=1)

    # A server disconnects before the announced Content-Length. Neither stdout
    # nor a forced extraction should see any partial data.
    cli("partial", "init", data=f"paster\nhttp://{intercept}/partial\nx\n".encode())
    intact = root / "intact"
    intact.mkdir()
    (intact / "keep").write_bytes(b"original")
    for args in (("ps",), ("pf", "-f", intact), ("i", "--json")):
        cli("partial", *args, error=b"net-clipboard:", status=1)
    assert list(intact.iterdir()) == [intact / "keep"]
    assert (intact / "keep").read_bytes() == b"original"
    prev = None
    for raw in (b"", b"a\rb\r\nc\n", bytes(range(256)), b"\0" + os.urandom((1 << 20) - 1)):
        cli("copier", "cs", data=raw)
        meta = json.loads(cli("paster", "i", "--json", "-v", info_size=True))
        assert meta["has_string"] and not meta["has_files"] and meta["formats"] == ["Byte string"]
        assert meta["original_size"] == len(raw) and meta["format_sizes"] == [len(raw)]
        assert 86390 < meta["expires"] - time.time() <= 86400
        assert len(meta["revision"]) == 32 and meta["revision"] != prev
        prev = meta["revision"]
        assert cli("copier", "info", "--field", "revision") == prev.encode() + b"\n"
        assert cli("paster", "i", "-f", "expires") == f'{meta["expires"]}\n'.encode()
        assert cli("paster", "ps", "-q") == raw
    if wine:
        windows("--interop", "binary", addr)
    cli("copier", "copy-string", "literal")
    assert cli("paster", "-v", "paste-string") == b"literal"
    cli("paster", "paste", error=b"no files", status=4)
    msg = "你好\n📊".encode()
    cli("copier", "cs", data=msg)
    assert cli("paster", "ps") == msg
    proxy = {"http_proxy": "http://" + intercept}
    cli("copier", "i", extra=proxy, error=b"HTTP 302")
    cli("paster", "ps", extra=proxy, error=b"HTTP 302")
    assert cli("paster", "ps", extra=dict(proxy, NO_PROXY="127.0.0.1")) == msg
    if wine:
        windows("--interop", "text", addr)
        cli("both", "cs", data=msg)
        revision = cli("both", "i", "-f", "revision")
        windows("--interop", "both", prefixed)
        assert cli("both", "i", "-f", "revision") != revision
        assert cli("both", "i", "-f", "formats") == b"Plain text\n"
        assert cli("both", "ps") == msg

    src = root / "资料"
    src.mkdir()
    (src / "空目录").mkdir()
    (src / "link").symlink_to(src)
    filename = "中文演示📊.pptx"
    data = b"\xab" * 100000
    (src / filename).write_bytes(data)
    (src / filename).chmod(0o555)
    (root / "empty").touch()
    (root / "CON").touch()
    cli("copier", "cf", "CON", error=b"reserved")
    cli("both", "copy", "./资料/", "empty")
    own = root / "own"
    own.mkdir()
    cli("both", "paste", own)
    assert (own / "资料" / filename).read_bytes() == data
    assert (own / "资料/空目录").is_dir()
    cli("copier", "copy", "./资料/", "empty")
    cli("paster", "ps", error=b"no plain text", status=4)
    meta = json.loads(cli("paster", "info", "--json"))
    assert meta["files"] == 2 and meta["directories"] == 2 and meta["names"] == ["资料", "empty"]
    assert cli("paster", "info", "-f", "format_sizes") == b""
    assert cli("paster", "info", "-f", "names") == "资料\nempty\n".encode()
    assert "资料/".encode() in cli("copier", "i")
    if wine:
        windows("--interop", "files", addr)
    dest = root / "out"
    dest.mkdir()
    (dest / "empty").write_bytes(b"keep")
    cli("paster", "pf", dest, error=b"exists")
    assert not (dest / "资料").exists()
    (dest / "资料").symlink_to(src)
    cli("paster", "pf", "-f", dest, error=b"symlink")
    (dest / "资料").unlink()
    (dest / "资料").mkdir()
    output = dest / "资料" / filename
    output.symlink_to(dest / "empty")
    cli("paster", "pf", "-f", dest, error=b"symlink")
    assert (dest / "empty").read_bytes() == b"keep"
    output.unlink()
    cli("paster", "paste-file", "--force", dest)
    assert output.read_bytes() == data and stat.S_IMODE(output.stat().st_mode) == 0o400
    assert abs(output.stat().st_mtime_ns - (src / filename).stat().st_mtime_ns) < 100
    assert (dest / "资料/空目录").is_dir() and not (dest / "资料/link").is_symlink()
    assert (dest / "empty").stat().st_size == 0
    if wine:
        cli("both", "cf", src / filename)
        revision = cli("both", "i", "-f", "revision")
        windows("--interop", "both-file", addr)
        assert cli("both", "i", "-f", "revision") != revision
        cli("both", "pf", own)
        assert (own / filename).read_bytes() == data

        windows("--interop", "send", addr)
        meta = json.loads(cli("paster", "info", "--json"))
        assert meta["has_string"] and meta["has_files"] and meta["names"] == ["资料"]
        assert cli("paster", "ps") == "你好\r\n📊".encode()
        output.unlink()
        cli("paster", "paste", cwd=dest)
        assert output.read_bytes() == data
        client_log = build / "e2e-client.log"
        client_log.write_bytes(b"")
        windows("--e2e", addr, str(PureWindowsPath(os.path.relpath(client_log))), intercept)
        trace = client_log.read_bytes()
        assert b"/warning" in trace and b"private-test-token" not in trace
    print("End-to-end tests passed", "(including Windows)" if wine else "(Linux)")
