"""Exercise the real CLI against a local server, optionally with Windows peers."""
import os
from pathlib import Path
import socket
import stat
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack

build = Path("build").resolve()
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


def cli(role, *args, data=b"", error=None, extra=None, cwd=None):
    settings = dict(env, XDG_CONFIG_HOME=str(root / role))
    settings.update(extra or {})
    p = subprocess.run([build / "net-clipboard", *args], input=data, capture_output=True,
                       cwd=cwd or root, env=settings, timeout=30)
    assert (p.returncode != 0) == bool(error), (args[0], p.returncode, p.stderr)
    assert b"p\xc3\xa4ssword" not in p.stderr
    if error:
        assert error in p.stderr and not p.stdout, (args[0], p.stderr)
    return p.stdout


def windows(*args):
    subprocess.run([wine, build / "tests.exe", *args], check=True, timeout=100)


with ExitStack() as stack:
    root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
    log = stack.enter_context((build / "e2e-server.log").open("w"))
    start(stack, [build / "net-clipboard-server", "-http", addr], addr, log)
    start(stack, [sys.executable, "-I", "client/tests/intercept_server.py", sys.argv[2]], intercept, log)
    for role in ("copier", "paster"):
        settings = f"{role}\nhttp://{addr}\n测试用户\npässword\n".encode()
        cli(role, "init", data=settings)
        cfg = root / role / "net-clipboard/config.ini"
        assert stat.S_IMODE(cfg.stat().st_mode) == 0o600
        assert stat.S_IMODE(cfg.parent.stat().st_mode) == 0o700
        assert "pässword" not in cfg.read_text()
        cli(role, "init", data=settings, error=b"already exists")
    cfg.chmod(0o644)
    cli("paster", "ps", error=b"0600")
    cfg.chmod(0o600)
    cli("paster", "cf", "nonexistent", error=b"cannot upload")
    cli("paster", "copy-string", error=b"cannot upload")
    cli("paster", "ps", error=b"no clip")
    cli("copier", "cs", data=b"bad\0text", error=b"UTF-8")
    cli("copier", "cs", data=b"\xc0\x80", error=b"UTF-8")
    cli("copier", "copy-string", "literal")
    assert cli("paster", "-v", "paste-string") == b"literal"
    cli("paster", "paste", error=b"no files")
    msg = "你好\n📊".encode()
    cli("copier", "cs", data=msg)
    assert cli("paster", "ps") == msg
    proxy = {"http_proxy": "http://" + intercept}
    cli("paster", "ps", extra=proxy, error=b"HTTP 302")
    assert cli("paster", "ps", extra=dict(proxy, NO_PROXY="127.0.0.1")) == msg
    if wine:
        windows("--interop", "text", addr)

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
    cli("copier", "copy", "./资料/", "empty")
    cli("paster", "ps", error=b"no plain text")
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
        windows("--interop", "send", addr)
        assert cli("paster", "ps") == msg
        output.unlink()
        cli("paster", "paste", cwd=dest)
        assert output.read_bytes() == data
        windows("--e2e", addr, r"build\e2e-client.log", intercept)
    print("End-to-end tests passed", "(including Windows)" if wine else "(Linux)")
