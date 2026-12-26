#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Package four Emscripten builds for an offline release or a Jenkins build."""
import argparse
from contextlib import nullcontext
from hashlib import sha256
from html import escape
from io import BytesIO
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from urllib.parse import urlencode
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
TARGETS = {"st-jit": "Jit", "st": "Release", "mt-jit": "MultiThreadedJit", "mt": "MultiThreaded"}
JENKINS_TARGETS = {**TARGETS, "st-jit": "SingleThreadedJit", "st": "SingleThreaded"}
RUNTIME = ("boxedwine.html", "boxedwine.js", "boxedwine.wasm", "boxedwine.css", "boxedwine-shell.js", "fsfs.js")
PINBALL_HASH = "3fe21c974d6eaf3cb1cd1572672d46b700bbc3bbbf40ffed941a64197f7505df"


def checked(path, digest):
    with path.open("rb") as stream:
        h = sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    if h.hexdigest() != digest:
        raise ValueError(f"Unexpected SHA-256 for {path}")
    with ZipFile(path) as archive:
        if archive.testzip() is not None:
            raise ValueError(f"Bad ZIP entry in {path}")


def source_file(revision, path):
    return subprocess.check_output(["git", "show", f"{revision}:{path}"], cwd=ROOT)


def jenkins_runtime(directory):
    info = json.loads((directory / "build.json").read_bytes())
    revision, number = info["commit"], info["buildNumber"]
    if info["result"] != "SUCCESS" or not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise ValueError("Expected a successful Jenkins build with a full Git commit")
    if not isinstance(number, int) or number < 1:
        raise ValueError("Invalid Jenkins build number")
    path = directory / f"build-{number}.zip"
    if not any(a["name"] == path.name and a["size"] == path.stat().st_size for a in info["artifacts"]):
        raise ValueError(f"{path.name} does not match build.json")
    # Older Jenkins ZIPs omit fsfs.js even though the generated HTML loads it.
    support = {f: source_file(revision, "project/emscripten/" + f)
               for f in ("fsfs.js", "boxedwine-shell.js", "boxedwine.css")}
    files = {}
    with ZipFile(path) as archive:
        packaged = "Web/www/index.html" in archive.namelist()
        for slug, folder in JENKINS_TARGETS.items():
            for file in RUNTIME:
                key = f"Web/www/{slug}/{file}" if packaged else f"Web/{folder}/{file}"
                if not packaged and file == "fsfs.js" and key not in archive.namelist():
                    content = support[file]
                else:
                    content = archive.read(key)
                if file in support and content != support[file]:
                    raise ValueError(f"{key} does not match commit {revision}")
                files[slug, file] = content
    return revision, number, files


def build(args):
    if args.jenkins_build:
        revision, number, files = jenkins_runtime(args.jenkins_build)
    else:
        revision = subprocess.check_output(["git", "rev-parse", "--verify", "HEAD"], cwd=ROOT, text=True).strip()
        number = args.build_number
    header = source_file(revision, "include/boxedwine.h").decode()
    release = re.search(r'#define BOXEDWINE_VERSION_STR "([^"]+)"', header)[1]
    version = re.search(r'#define BOXEDWINE_VERSION_DISPLAY "([^"]+)"', header)[1]
    spec = json.loads(source_file(revision, "tools/buildWine/webgl_filesystems.json"))
    demo = json.loads(source_file(revision, "tools/jenkins/demos.example.json"))["demos"]["pinball.zip"]
    profile, = (p for p in spec["profiles"].values() if p["filename"] == demo["root"])
    if args.filesystem:
        if args.filesystem.name != demo["root"] or args.filesystem.stat().st_size != profile["size"]:
            raise ValueError("Use the web ZIP pinned by webgl_filesystems.json")
        checked(args.filesystem, profile["sha256"])
    checked(args.pinball, PINBALL_HASH)
    query = urlencode({"root": demo["root"], "app": "pinball.zip", "p": demo["exe"],
                       **demo["urlParams"], "rootBase": "../data/", "appBase": "../data/"}, safe="/")
    label = f"{release} build {number}" if number else release
    fs = profile["filesystem_version"]
    filename = profile["filename"]
    tokens = {"RELEASE": label, "VERSION": version, "COMMIT": revision, "FS": fs,
              "SETUP": "The example works offline.",
              "GUIDE_SETUP": "Wine 11.0 is included. You can try all four builds offline.",
              "QUERY": escape(query), "HEADERS": escape((HERE / "www/.htaccess").read_text().strip())}
    if args.jenkins_output:
        # A release branch can move to a newer filesystem after this build ships.
        if not re.fullmatch(r"[0-9]+", fs) or not re.fullmatch(r"[A-Za-z0-9._-]+-web\.zip", filename):
            raise ValueError("Expected a numbered web filesystem")
        url = f"https://boxedwine.org/v2/{fs}/{filename}"
        tokens["SETUP"] = (
            f"The first launch downloads Wine filesystem {fs} ({profile['size'] / 1e6:.1f} MB).\n"
            "All four builds can then run offline. If the download fails, or if you\n"
            "want to host the demo yourself, download this file manually\n"
            f"  {url}\n"
            f"Save it as www/data/{filename} inside this Web folder.\n"
            "Keep the ZIP compressed and start the launcher again.")
        tokens["GUIDE_SETUP"] = (
            f"The launcher downloads Wine filesystem {fs} on first use. All four builds then work offline. "
            f'If the download fails or you want to host the demo yourself, <a href="{url}">download the Wine ZIP</a> '
            f'and save it as <code>www/data/{filename}</code> inside the Web folder. Keep it compressed.')
    suffix = f"build{number}" if number else revision[:9]
    name = f"Boxedwine-{release}-Web-{suffix}"
    dest = args.jenkins_output or args.output / (name + ".zip")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=dest.parent) as staging:
        temp = Path(staging) / dest.name
        with (nullcontext() if args.jenkins_output else ZipFile(temp, "w")) as archive:
            def add(filename, data, executable=False):
                if archive is None:
                    path = temp / filename
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(data.encode("utf-8") if isinstance(data, str) else data)
                    if executable:
                        path.chmod(0o755)
                    return
                info = ZipInfo(name + "/" + filename)
                info.create_system = 3
                info.external_attr = (0o100755 if executable else 0o100644) << 16
                compression = ZIP_STORED if filename.endswith(".zip") else ZIP_DEFLATED
                archive.writestr(info, data, compress_type=compression)

            def template(filename):
                text = (HERE / filename).read_text(encoding="utf-8")
                for key, value in tokens.items():
                    text = text.replace(f"@@{key}@@", value)
                if "@@" in text:
                    raise ValueError(f"Unknown template field in {filename}")
                add(filename, text)

            for doc in ("README.txt", "www/index.html", "www/guide.html"):
                template(doc)
            for item in ("style.css", ".htaccess", "checks.js"):
                add("www/" + item, (HERE / "www" / item).read_bytes())
            for item in sorted((HERE / "www/assets").iterdir()):
                if item.suffix in {".woff2", ".webp", ".txt"}:
                    add("www/assets/" + item.name, item.read_bytes())
            icon = ROOT / "project/mac-xcode/Boxedwine/Media.xcassets/AppIcon.appiconset/icon_128x128.png"
            add("www/assets/boxedwine.png", icon.read_bytes())
            add("www/favicon.ico", (ROOT / "project/msvc/BoxedWine/app.ico").read_bytes())
            for slug, folder in TARGETS.items():
                for file in RUNTIME:
                    content = files[slug, file] if args.jenkins_build else (args.build / folder / file).read_bytes()
                    if not content or (file.endswith(".wasm") and not content.startswith(b"\x00asm")):
                        raise ValueError(f"Invalid {folder}/{file}")
                    add(f"www/{slug}/{file}", content)
            add("www/data/pinball.zip", args.pinball.read_bytes())
            # The stock JIT shells probe for a recording beside each app. An empty
            # ZIP keeps both targets in normal live compilation mode without a 404.
            cache = BytesIO()
            with ZipFile(cache, "w"):
                pass
            add("www/data/pinball-jit-modules.zip", cache.getvalue())
            if args.filesystem:
                add("www/data/" + filename, args.filesystem.read_bytes())
            else:
                pin = {key: profile[key] for key in ("filename", "filesystem_version", "size", "sha256")}
                add("launchers/filesystem.json", json.dumps(pin, indent=2) + "\n")
            for shell in ("Start Windows.cmd", "Start Linux.sh", "Start Mac.command"):
                text = (HERE / shell).read_text()
                add(shell, text.replace("\n", "\r\n") if shell.endswith(".cmd") else text, True)
            for file in ("windows-amd64.exe", "windows-arm64.exe", "linux-amd64", "linux-arm64", "darwin-arm64"):
                add("launchers/" + file, (args.launchers / file).read_bytes(), True)
            add("launchers/Go-LICENSE.txt", (args.launchers / "Go-LICENSE.txt").read_bytes())
            for file in ("main.go", "main_test.go", "filesystem.go", "filesystem_test.go", "build.sh"):
                add("launchers/source/" + file, (HERE / "runner" / file).read_text(), file.endswith(".sh"))
            for title, path in {"Boxedwine": "license.txt", "SoftFloat": "lib/softfloat/COPYING.txt",
                                "libudfread": "lib/libudfread/COPYING", "SIMDe": "lib/simde/COPYING",
                                "SDL": "project/mac-xcode/Boxedwine/BoxedwineUI/Licensing/Notices/SDL.txt", "AsmJit": "lib/asmjit/LICENSE.md"}.items():
                add(f"licenses/{title}.txt", (ROOT / path).read_bytes())
            add("licenses/zlib.txt", (ROOT / "lib/zlib/zlib.h").read_bytes().split(b"*/", 1)[0] + b"*/\n")
            add("licenses/Emscripten.txt", args.emscripten_license.read_bytes())
        temp.replace(dest)
    print(dest.resolve())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    engine = parser.add_mutually_exclusive_group()
    engine.add_argument("--build", type=Path, default=HERE.parent / "Build")
    engine.add_argument("--jenkins-build", type=Path, help="Directory containing build.json and build-N.zip")
    parser.add_argument("--launchers", type=Path, required=True)
    parser.add_argument("--emscripten-license", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--filesystem", type=Path, help="Include this pinned web ZIP in an offline release")
    mode.add_argument("--jenkins-output", type=Path, help="Create the Web directory with first-run download")
    parser.add_argument("--build-number", type=int, help="Jenkins build number for freshly built players")
    parser.add_argument("--pinball", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=ROOT / "tmp/web-release/dist")
    build(parser.parse_args())
