#!/usr/bin/env python3
"""Check D3D8 framebuffer colors, row pitch and readback after presentation."""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import sys
import zipfile


ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/jenkins"))
import run_emscripten_automation as automation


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
    spec = importlib.util.spec_from_file_location("popup_composition",
        Path(__file__).with_name("popup-composition.py"))
    popup = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(popup)
    script = """VERSION=3
TIMEOUT=180
PRESSDURATION=100
MODIFIERS=0
SCREENSHOT=20,20,20,20,green.png
KEYDOWN=41
KEYUP=41
DONE
"""
    with zipfile.ZipFile(cache / "framebuffer.zip", "x", zipfile.ZIP_DEFLATED) as archive:
        archive.write(exe, "files/probe.exe")
        archive.writestr("automation/play/script.txt", script)
        archive.writestr("automation/play/green.png", popup.solid_png((20, 190, 50)))
    phase = dict(phase="play", cwd="/files", program="probe.exe",
        options=["-resolution", "640x480", "-bpp", "32"], args=[],
        script="/automation/play/script.txt", graphics="opengl", webgl_thread_canvas=False)
    inputs = dict(runtime={name: automation.digest(build / name) for name in
        ("boxedwine.wasm", "boxedwine.js", "boxedwine-shell.js", "boxedwine.html")},
        filesystem_sha256=automation.digest(filesystem), exe_sha256=automation.digest(exe),
        source_sha256=automation.digest(Path(__file__).with_suffix(".c")),
        recording_sha256=hashlib.sha256(script.encode()).hexdigest())
    (output / "inputs.json").write_text(json.dumps(inputs, indent=2) + "\n")
    case_dir = output / "case"
    result = automation.run_app(automation.find_chrome(args.chrome), build, cache,
        "framebuffer", [phase], case_dir, 0, 300, 1)
    console = case_dir / "attempt-1/play/console.log"
    text = console.read_text(errors="replace") if console.exists() else ""
    # Wine's console can emit cursor movement for spaces in guest printf.
    text = re.sub(r"\x1b\[\d*C", " ", text)
    text = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", text)
    numeric_pass = bool(re.search(r"FRAMEBUFFER_READBACK_PASS\s+checks=60\s+failures=0\b", text))
    passed = result["passed"] and numeric_pass and "FRAMEBUFFER_READBACK_FAIL" not in text
    report = dict(passed=passed, numeric_checks_passed=numeric_pass, result=result)
    (output / "result.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report), flush=True)
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
