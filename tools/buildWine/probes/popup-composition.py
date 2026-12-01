#!/usr/bin/env python3
"""Check that repainting a background window preserves a clean foreground window."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import sys
import zipfile
import zlib


ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/jenkins"))
import run_emscripten_automation as automation


def solid_png(color):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = (b"\0" + bytes(color) * 20) * 20
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 20, 20, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--filesystem", type=Path, required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--chrome")
    args = parser.parse_args()
    build, filesystem, exe, output = (p.resolve() for p in
        (args.build, args.filesystem, args.exe, args.output))
    if not build.is_dir() or not filesystem.is_file() or not exe.is_file():
        parser.error("build, filesystem, and compiled probe must exist")
    output.mkdir(parents=True)
    cache = output / "cache"
    cache.mkdir()
    try:
        (cache / "filesystem.zip").hardlink_to(filesystem)
    except OSError:
        shutil.copyfile(filesystem, cache / "filesystem.zip")
    # Wait for startup separately, then require the foreground to survive a
    # confirmed background repaint. Blue proves the repaint actually occurred.
    script = """VERSION=3
TIMEOUT=120
PRESSDURATION=200
MODIFIERS=0
SCREENSHOT=270,270,20,20,green.png
TIMEOUT=20
KEYDOWN=5
KEYUP=5
WHILEWAITING=2,KEY,5
SCREENSHOT=120,120,20,20,blue.png
WHILEWAITING=0
SCREENSHOT=270,270,20,20,green.png
KEYDOWN=41
KEYUP=41
DONE
"""
    with zipfile.ZipFile(cache / "popupredraw.zip", "x", zipfile.ZIP_DEFLATED) as archive:
        archive.write(exe, "files/popup-composition.exe")
        archive.writestr("automation/play/script.txt", script)
        for name, color in (("green", (20, 190, 50)), ("blue", (20, 40, 210))):
            archive.writestr("automation/play/" + name + ".png", solid_png(color))
    phase = dict(phase="play", cwd="/files", program="popup-composition.exe",
                 options=["-resolution", "800x600", "-bpp", "32"], args=[],
                 script="/automation/play/script.txt", graphics="opengl", webgl_thread_canvas=False)
    inputs = dict(runtime={name: automation.digest(build / name) for name in
                           ("boxedwine.wasm", "boxedwine.js", "boxedwine-shell.js", "boxedwine.html")},
                  filesystem_sha256=automation.digest(filesystem), exe_sha256=automation.digest(exe),
                  source_sha256=automation.digest(Path(__file__).with_suffix(".c")),
                  recording_sha256=hashlib.sha256(script.encode()).hexdigest())
    (output / "inputs.json").write_text(json.dumps(inputs, indent=2) + "\n")
    case_dir = output / "case"
    result = automation.run_app(automation.find_chrome(args.chrome), build, cache,
                                "popupredraw", [phase], case_dir, 0, 240, 1)
    console = case_dir / "attempt-1/play/console.log"
    text = console.read_text(errors="replace") if console.exists() else ""
    checks = dict(foreground_checks=text.count("script: screen shot matched, green.png"),
                  background_checked="script: screen shot matched, blue.png" in text)
    # Guest stdout can interleave with recorder output. The blue checkpoint
    # proves that the guest handled the repaint without relying on that text.
    passed = result["passed"] and checks["foreground_checks"] == 2 and checks["background_checked"]
    report = dict(passed=passed, checks=checks, result=result)
    (output / "result.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report), flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
