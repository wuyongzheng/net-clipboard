"""Generate matching Make, C++ and Windows resource versions from Git."""
import os
from pathlib import Path
import re
import subprocess
import sys

NUMBER = r"(0|[1-9][0-9]{0,4})"
TAG = rf"v{NUMBER}\.{NUMBER}\.{NUMBER}"


def version():
    tag = os.environ.get("NC_RELEASE_TAG")
    if tag:
        # The triggering tag is authoritative even on shallow CI checkouts.
        if not re.fullmatch(TAG, tag):
            sys.exit("Expected a release tag of the form vX.Y.Z")
        return tag[1:]

    try:
        description = subprocess.check_output(
            ["git", "describe", "--tags", "--dirty", "--always", "--match", "v[0-9]*.[0-9]*.[0-9]*"],
            stderr=subprocess.DEVNULL, text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "dev"
    if re.fullmatch(TAG + r"(-[0-9]+-g[0-9a-f]+)?(-dirty)?", description):
        return description[1:]
    if re.fullmatch(r"[0-9a-f]+(-dirty)?", description):
        return "dev-g" + description
    return "dev"


def write_changed(path, text):
    data = text.encode("ascii")
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def generate(directory):
    value = version()
    numbers = value.split("-")[0] if not value.startswith("dev") else "0.0.0"
    if any(int(n) > 65535 for n in numbers.split(".")):
        sys.exit("Windows version components must be at most 65535")
    directory.mkdir(parents=True, exist_ok=True)
    write_changed(directory / "nc_version.h",
                  f'#define NC_VERSION "{value}"\n'
                  f'#define NC_FILE_VERSION {numbers.replace(".", ",")},0\n')
    write_changed(directory / "version.mk", f"NC_BUILD_VERSION={value}\n")


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
