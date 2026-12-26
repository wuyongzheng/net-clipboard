"""Exercise the build version generator without changing the project checkout."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def git(*args):
    return subprocess.check_output(["git", *args], cwd=root, env=env, text=True).strip()


def check(expected, numeric, tag=""):
    subprocess.run([sys.executable, script, "build"], cwd=root, check=True,
                   env=dict(env, NC_RELEASE_TAG=tag))
    assert (root / "build/version.mk").read_text() == f"NC_BUILD_VERSION={expected}\n"
    header = (root / "build/nc_version.h").read_text()
    assert f'#define NC_VERSION "{expected}"' in header
    assert f"#define NC_FILE_VERSION {numeric},0" in header


script = Path(__file__).resolve().with_name("version.py")
env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    check("dev", "0,0,0")
    git("init", "-q")
    git("config", "user.name", "Version test")
    git("config", "user.email", "test@example.invalid")
    source = root / "source"
    source.write_text("one")
    git("add", "source")
    git("commit", "-qm", "First")
    git("tag", "v1.2.3")
    check("1.2.3", "1,2,3")
    source.write_text("two")
    check("1.2.3-dirty", "1,2,3")
    git("commit", "-qam", "Second")
    check("1.2.3-1-g" + git("rev-parse", "--short", "HEAD"), "1,2,3")
    git("tag", "v1.3.0")
    check("1.3.0", "1,3,0")
    check("2.0.1", "2,0,1", "v2.0.1")
    for tag in ("1.2.3", "v1.2", "v01.2.3", "v1.2.3-rc", "v65536.0.0"):
        result = subprocess.run([sys.executable, script, "build"], cwd=root, stderr=subprocess.PIPE,
                                env=dict(env, NC_RELEASE_TAG=tag))
        assert result.returncode != 0, tag
print("Build version tests passed")
