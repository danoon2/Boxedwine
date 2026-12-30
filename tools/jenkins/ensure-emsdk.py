"""Provision one SDK per pinned version, even on parallel Jenkins executors."""

import fcntl
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def ensure_sdk(root, version):
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError(f"Invalid emsdk version: {version!r}")

    root.mkdir(parents=True, exist_ok=True)
    sdk = root / version
    # Each emsdk installation has just one upstream/ and .emscripten.
    # Never activate a different version in a tree another job might use.
    with (root / (version + ".lock")).open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        ready = sdk / ".boxedwine-ready"
        if ready.is_file():
            return
        if not sdk.exists():
            with tempfile.TemporaryDirectory(dir=root, prefix=version + ".") as temp:
                checkout = Path(temp) / "emsdk"
                subprocess.run(["git", "clone", "--depth", "1", "--branch", version,
                                "https://github.com/emscripten-core/emsdk.git", str(checkout)],
                               check=True)
                subprocess.run(["./emsdk", "install", version], cwd=checkout, check=True)
                checkout.rename(sdk)
        # Activate at the final path. If interrupted, retry under the lock.
        subprocess.run(["./emsdk", "activate", version], cwd=sdk, check=True)
        ready.touch()


if __name__ == "__main__":
    try:
        ensure_sdk(Path(sys.argv[1]), sys.argv[2])
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"Cannot prepare Emscripten: {error}")
