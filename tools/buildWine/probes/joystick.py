"""Run the joystick probe against a native Boxedwine recorder build."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def run(args, version, mode):
    with tempfile.TemporaryDirectory(prefix="boxedwine-joystick-") as work:
        base = Path(work)
        root = base / "root"
        root.mkdir()
        bindir = base / "bin"
        bindir.mkdir()
        probe = "panel.exe" if args.panel else f"joy{version}.exe"
        shutil.copyfile(args.bin / probe, bindir / probe)
        env = os.environ.copy()
        env.pop("BOXEDWINE_TEST_JOYSTICK", None)
        if mode != "inspect":
            env["BOXEDWINE_TEST_JOYSTICK"] = mode
            env["SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"] = "1"
        cmd = [args.engine.resolve(), "-root", root]
        if args.overlay:
            cmd += ["-zip", args.overlay.resolve()]
        cmd += ["-zip", args.filesystem.resolve(), "-nosound", "-hideWindow",
                "-env", "WINEDEBUG=fixme-all", "-mount", bindir, "/mnt/probes",
                "-w", "/mnt/probes", "/bin/wine", f"/mnt/probes/{probe}", "result.txt", mode]
        result = subprocess.run(cmd, cwd=base, env=env, timeout=120,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        path = bindir / "result.txt"
        report = path.read_text(errors="replace") if path.exists() else ""
        print(report, flush=True)
        expected = {"stick": "PASS joystick", "pad": "PASS gamepad", "inspect": "PASS read controller"}
        marker = "PASS joy.cpl" if args.panel else expected[mode]
        # The recorder can exit 1 after a successful run with no playback.
        if (result.returncode not in (0, 1) or b"Boxedwine shutdown" not in result.stdout
                or not report.rstrip().endswith(marker)):
            raise SystemExit(f"{probe} {mode} failed ({result.returncode})\n"
                             + result.stdout[-2000:].decode(errors="replace"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("filesystem", type=Path)
    parser.add_argument("bin", type=Path)
    parser.add_argument("--overlay", type=Path)
    parser.add_argument("--inspect", action="store_true")
    parser.add_argument("--panel", action="store_true", help="Exercise all four joy.cpl tabs twice")
    options = parser.parse_args()
    if options.inspect:
        run(options, 8, "inspect")
    else:
        if not options.panel:
            run(options, 7, "stick")
        run(options, 8, "stick")
        run(options, 8, "pad")
