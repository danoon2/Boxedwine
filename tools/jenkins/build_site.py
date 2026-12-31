#!/usr/bin/env python3
import argparse
import hashlib
import html
import json
import os
import re
import shutil
import subprocess
import sys
import zipfile
import urllib.request
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import parse_qsl, quote, unquote, urlsplit

from publish_site_state import demo_archive_info


REPO_ROOT = Path(__file__).resolve().parents[2]
BUILD_WINE_DIR = REPO_ROOT / "tools" / "buildWine"
if str(BUILD_WINE_DIR) not in sys.path:
    sys.path.insert(0, str(BUILD_WINE_DIR))

import webgl_filesystem
import webgl_build_identity


DEFAULT_PUBLIC_URL = "https://boxedwine.org/builds/"
DEFAULT_DEMO_ROOT_ZIP = "TinyCore15Wine11.0-web.zip"
FULL_DEMO_ROOT_ZIP = "TinyCore15Wine11.0.zip"
LEGACY_DEMO_ROOT_ZIP = "boxedwine.zip"
PREVIOUS_DEMO_ROOT_ZIP = "boxedwine.3.zip"
PREVIOUS_GDI_ROOT_ZIP = "boxedwine.gdi.3.zip"
DEFAULT_DEMO_ROOT_CONFIG = BUILD_WINE_DIR / "webgl_filesystems.json"
DEMO_RUNNER_SPECS = (
    ("st", "Single Threaded", "single_threaded_dir"),
    ("mt", "Multi Threaded", "multi_threaded_dir"),
    ("st-jit", "Single Threaded JIT", "single_threaded_jit_dir"),
    ("mt-jit", "Multi Threaded JIT", "multi_threaded_jit_dir"),
)
WINE_WINDOWS_VERSIONS = frozenset(
    {
        "win11",
        "win10",
        "win81",
        "win8",
        "win2008r2",
        "win7",
        "win2008",
        "vista",
        "win2003",
        "winxp64",
        "winxp",
        "win2k",
        "winme",
        "win98",
        "win95",
        "nt40",
        "nt351",
        "win31",
        "win30",
        "win20",
    }
)


def slugify(value):
    value = value.strip().replace("/", "__")
    value = re.sub(r"[^A-Za-z0-9._-]+", "-", value)
    return value.strip("-") or "unknown"


def read_json(path, default):
    try:
        with path.open("r", encoding="utf-8") as file:
            return json.load(file)
    except FileNotFoundError:
        return default


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8") as file:
        json.dump(data, file, indent=2, sort_keys=True)
        file.write("\n")


def copy_artifacts(artifact_paths, build_dir):
    artifact_dir = build_dir / "artifacts"
    artifacts = []
    for artifact_path in artifact_paths:
        source = Path(artifact_path)
        if not source.exists():
            continue
        artifact_dir.mkdir(parents=True, exist_ok=True)
        destination = artifact_dir / source.name
        shutil.copy2(source, destination)
        artifacts.append(
            {
                "name": source.name,
                "path": destination.relative_to(build_dir.parents[3]).as_posix(),
                "size": destination.stat().st_size,
            }
        )
    return artifacts


def copy_log(log_path, build_dir):
    if not log_path:
        return None

    source = Path(log_path)
    if not source.exists():
        return None

    destination = build_dir / "console.log"
    shutil.copy2(source, destination)
    return {
        "name": destination.name,
        "path": destination.relative_to(build_dir.parents[3]).as_posix(),
        "size": destination.stat().st_size,
    }


def copy_tree_contents(source, destination, skip_zip=False):
    source = Path(source)
    if not source.exists():
        return
    destination.mkdir(parents=True, exist_ok=True)
    for item in source.iterdir():
        if skip_zip and item.is_file() and item.suffix.lower() == ".zip":
            continue
        target = destination / item.name
        if item.is_dir():
            if target.exists():
                shutil.rmtree(target)
            shutil.copytree(item, target)
        else:
            shutil.copy2(item, target)


def link_or_copy(source, destination):
    source = Path(source)
    destination = Path(destination)
    if destination.exists() or destination.is_symlink():
        destination.unlink()
    try:
        relative_source = os.path.relpath(source, destination.parent)
        destination.symlink_to(relative_source)
    except OSError:
        shutil.copy2(source, destination)


def normalize_demo_program(program):
    prefix = "home/username/.wine/drive_c/"
    if program.startswith(prefix):
        return "c:/" + program[len(prefix):]
    return program


def normalize_demo_url_params(params):
    if params is None:
        return []
    if isinstance(params, str):
        return [
            (key, value)
            for key, value in parse_qsl(params.lstrip("?&"), keep_blank_values=True)
            if key
        ]
    if isinstance(params, dict):
        return [
            (str(key), str(value))
            for key, value in params.items()
            if key
        ]
    return []


def apply_demo_settings(program, url_params, windows_version=None, direct_draw_renderer=None):
    if not windows_version and direct_draw_renderer is None:
        return program, url_params

    if windows_version:
        windows_version = str(windows_version).lower()
        if windows_version not in WINE_WINDOWS_VERSIONS:
            raise ValueError(f"Invalid Wine Windows version: {windows_version}")
    if direct_draw_renderer is not None:
        direct_draw_renderer = str(direct_draw_renderer).lower()
        if direct_draw_renderer not in {"opengl", "gdi"}:
            raise ValueError(f"Invalid DirectDraw renderer: {direct_draw_renderer}")
    if not program:
        raise ValueError("A demo with launch settings must specify an executable")

    original_args = []
    remaining_params = []
    for key, value in url_params:
        if key == "args":
            original_args.append(value)
        else:
            remaining_params.append((key, value))

    commands = []
    if direct_draw_renderer is not None:
        commands.append(
            'reg add "HKCU\\Software\\Wine\\Direct3D" '
            f'/v DirectDrawRenderer /t REG_SZ /d {direct_draw_renderer} /f'
        )
    if windows_version:
        app_name = Path(program.replace("\\", "/")).name
        commands.append(
            f'reg add "HKCU\\Software\\Wine\\AppDefaults\\{app_name}" '
            f"/v Version /t REG_SZ /d {windows_version} /f"
        )
    command = '/c ' + ' && '.join([*commands, f'"{program}"'])
    if original_args:
        command += " " + " ".join(original_args)

    remaining_params.append(("args", command))
    return "cmd", remaining_params


def normalize_demo_root(root, default_root):
    if not root:
        return default_root

    root = str(root)
    if Path(root).name != root or not root.lower().endswith(".zip"):
        raise ValueError(f"Invalid demo root ZIP name: {root}")
    return root


def title_from_zip(zip_path):
    name = zip_path.stem
    name = re.sub(r"[-_]+", " ", name)
    name = re.sub(r"(?<=[a-z])(?=[A-Z0-9])", " ", name)
    return name.title()


def load_demo_manifest(demo_source):
    manifest = read_json(Path(demo_source) / "demos.json", {})
    return demo_manifest_entries(manifest)


def demo_manifest_entries(manifest):
    if isinstance(manifest, list):
        return {
            item.get("zip", ""): item
            for item in manifest
            if isinstance(item, dict) and item.get("zip")
        }
    if isinstance(manifest, dict):
        demos = manifest.get("demos", manifest)
        if isinstance(demos, list):
            return {
                item.get("zip", ""): item
                for item in demos
                if isinstance(item, dict) and item.get("zip")
            }
        if isinstance(demos, dict):
            return {
                key: value
                for key, value in demos.items()
                if isinstance(value, dict)
            }
    return {}


def get_remote_branch_slugs():
    try:
        output = subprocess.check_output(
            ["git", "ls-remote", "--heads", "origin"],
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=30,
        )
    except Exception:
        return set()

    slugs = set()
    for line in output.splitlines():
        if "refs/heads/" not in line:
            continue
        branch = line.split("refs/heads/", 1)[1].strip()
        if branch:
            slugs.add(slugify(branch))
    return slugs


def get_open_pr_slugs():
    """Return open GitHub PR job names, or None when their state is unknown."""
    repository = os.environ.get("BUILD_SITE_GITHUB_REPOSITORY", "danoon2/Boxedwine")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository):
        print("Invalid BUILD_SITE_GITHUB_REPOSITORY; preserving PR builds", file=sys.stderr)
        return None
    slugs = set()
    try:
        page = 1
        while True:
            url = f"https://api.github.com/repos/{repository}/pulls?state=open&per_page=100&page={page}"
            request = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json", "User-Agent": "boxedwine-build-publisher"})
            with urllib.request.urlopen(request, timeout=30) as response:
                pulls = json.load(response)
            if not isinstance(pulls, list):
                raise ValueError("GitHub returned an invalid pull request list")
            for pull in pulls:
                number = pull.get("number") if isinstance(pull, dict) else None
                if type(number) is not int or number < 1:
                    raise ValueError("GitHub returned an invalid pull request number")
                slugs.add(f"PR-{number}")
            if len(pulls) < 100:
                return slugs
            page += 1
    except (OSError, ValueError, TypeError) as error:
        print(f"Unable to list open pull requests; preserving PR builds: {error}", file=sys.stderr)
        return None


def load_builds(site_dir):
    branches_dir = site_dir / "branches"
    branches = []
    if not branches_dir.exists():
        return branches

    for branch_dir in sorted(branches_dir.iterdir()):
        if not branch_dir.is_dir():
            continue
        branch_meta = read_json(branch_dir / "branch.json", {})
        builds = []
        for build_json in branch_dir.glob("builds/*/build.json"):
            builds.append(read_json(build_json, {}))
        builds.sort(key=lambda build: int(build.get("buildNumber", 0)), reverse=True)
        branches.append(
            {
                "name": branch_meta.get("name", branch_dir.name),
                "slug": branch_dir.name,
                "builds": builds,
            }
        )
    branches.sort(key=lambda branch: branch["name"].lower())
    return branches


def prune_old_builds(branch_dir, keep):
    build_dirs = [path for path in (branch_dir / "builds").glob("*") if path.is_dir()]
    build_dirs.sort(key=lambda path: int(path.name) if path.name.isdigit() else -1, reverse=True)
    for old_build_dir in build_dirs[keep:]:
        shutil.rmtree(old_build_dir)


def prune_removed_demo_branches(site_dir):
    active_branch_slugs = get_remote_branch_slugs()
    open_pr_slugs = get_open_pr_slugs()

    def removed(slug):
        if re.fullmatch(r"PR-[1-9][0-9]*", slug):
            return open_pr_slugs is not None and slug not in open_pr_slugs and slug not in active_branch_slugs
        return bool(active_branch_slugs) and slug not in active_branch_slugs

    branches_dir = site_dir / "branches"
    if branches_dir.exists():
        for branch_dir in branches_dir.iterdir():
            if branch_dir.is_dir() and removed(branch_dir.name):
                shutil.rmtree(branch_dir)

    demo_build_dir = site_dir / "demos" / "build"
    if demo_build_dir.exists():
        for branch_dir in demo_build_dir.iterdir():
            if branch_dir.is_dir() and removed(branch_dir.name):
                shutil.rmtree(branch_dir)


def repair_pr_default_demos(site_dir):
    """Restore the shared demo entry point if an older PR publish replaced it."""
    index = site_dir / 'demos/index.html'
    if not index.is_file() or not re.search(r'build/PR-[1-9][0-9]*/', index.read_text(encoding='utf-8')):
        return
    candidates = []
    for branch in load_builds(site_dir):
        slug = branch['slug']
        if re.fullmatch(r'PR-[1-9][0-9]*', slug):
            continue
        for build in branch['builds']:
            number = str(build.get('buildNumber', ''))
            if build.get('result', '').upper() == 'SUCCESS' and (site_dir / 'demos/build' / slug / number).is_dir():
                candidates.append((build.get('builtAt', ''), slug, number))
    if candidates:
        _, slug, number = max(candidates)
        target = f"build/{quote(slug, safe='')}/{quote(number, safe='')}/"
        escaped = html.escape(target, quote=True)
        index.write_text(f'<!doctype html><html><head><meta charset="utf-8">'
                         f'<meta http-equiv="refresh" content="0; url={escaped}">'
                         f'<title>Boxedwine Demos</title></head><body>'
                         f'<a href="{escaped}">Open Boxedwine demos</a></body></html>\n', encoding='utf-8')


def prune_old_demo_builds(site_dir, branch_slug, keep):
    branch_dir = site_dir / "demos" / "build" / branch_slug
    if not branch_dir.exists():
        return
    build_dirs = [path for path in branch_dir.iterdir() if path.is_dir()]
    build_dirs.sort(key=lambda path: int(path.name) if path.name.isdigit() else -1, reverse=True)
    for old_build_dir in build_dirs[keep:]:
        shutil.rmtree(old_build_dir)


def format_size(size):
    units = ["B", "KB", "MB", "GB"]
    value = float(size)
    for unit in units:
        if value < 1024 or unit == units[-1]:
            if unit == "B":
                return f"{int(value)} {unit}"
            return f"{value:.1f} {unit}"
        value /= 1024
    return f"{size} B"


def public_url_prefix(public_url):
    return str(public_url or "").rstrip("/")


def demo_build_path(branch_slug, build_number):
    return f"demos/build/{quote(str(branch_slug))}/{quote(str(build_number))}/"


def secure_public_href(path, public_url):
    public_url = public_url_prefix(public_url)
    if not public_url:
        return path
    return f"{public_url}/{path.lstrip('/')}"


def https_redirect_script():
    return """<script>
    if (location.protocol === "http:" && location.hostname && location.hostname !== "localhost" && location.hostname !== "127.0.0.1") {
      location.replace("https:" + location.href.substring(location.protocol.length));
    }
  </script>"""


def render_html(site_dir, branches, title, public_url):
    generated_at = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    safe_branches = json.dumps(branches, separators=(",", ":")).replace("</", "<\\/")
    safe_public_url = json.dumps(public_url_prefix(public_url))
    branch_count = len(branches)
    build_count = sum(len(branch["builds"]) for branch in branches)

    html_page = f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{html.escape(title)}</title>
  {https_redirect_script()}
  <style>
    :root {{
      color-scheme: light;
      --bg: #f3f5f7;
      --panel: #ffffff;
      --panel-soft: #f8fafc;
      --text: #17202a;
      --muted: #647184;
      --line: #d9e0e8;
      --success: #117a37;
      --failure: #bd2626;
      --running: #936a00;
      --unknown: #5d6573;
      --link: #155cc1;
      --selected: #e8f1ff;
      --selected-line: #86aee8;
    }}
    * {{ box-sizing: border-box; }}
    body {{
      margin: 0;
      background: var(--bg);
      color: var(--text);
      font: 15px/1.45 system-ui, -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif;
    }}
    header {{
      background: #202a35;
      color: #fff;
      padding: 24px 28px;
      border-bottom: 4px solid #4ba36f;
    }}
    h1 {{
      margin: 0;
      font-size: 28px;
      font-weight: 700;
      letter-spacing: 0;
    }}
    header p {{
      margin: 6px 0 0;
      color: #c9d3df;
    }}
    .layout {{
      display: grid;
      grid-template-columns: minmax(230px, 320px) minmax(0, 1fr);
      min-height: calc(100vh - 92px);
    }}
    .branch-index {{
      border-right: 1px solid var(--line);
      background: var(--panel);
      min-height: 100%;
    }}
    .index-header {{
      position: sticky;
      top: 0;
      z-index: 1;
      padding: 18px 18px 12px;
      background: var(--panel);
      border-bottom: 1px solid var(--line);
    }}
    .index-title {{
      margin: 0;
      font-size: 16px;
      font-weight: 700;
    }}
    .index-meta {{
      margin: 4px 0 0;
      color: var(--muted);
      font-size: 13px;
    }}
    .branch-list {{
      display: flex;
      flex-direction: column;
      padding: 8px;
    }}
    .branch-button {{
      display: grid;
      grid-template-columns: minmax(0, 1fr) auto;
      gap: 10px;
      width: 100%;
      border: 1px solid transparent;
      border-radius: 6px;
      background: transparent;
      color: var(--text);
      cursor: pointer;
      font: inherit;
      padding: 10px 9px;
      text-align: left;
    }}
    .branch-button:hover {{
      background: var(--panel-soft);
      border-color: var(--line);
    }}
    .branch-button.selected {{
      background: var(--selected);
      border-color: var(--selected-line);
    }}
    .branch-name {{
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
      font-weight: 650;
    }}
    .branch-count {{
      color: var(--muted);
      font-size: 13px;
    }}
    main {{
      min-width: 0;
      padding: 24px 28px;
    }}
    .branch-summary {{
      display: flex;
      align-items: flex-start;
      justify-content: space-between;
      gap: 16px;
      margin-bottom: 18px;
    }}
    h2 {{
      margin: 0;
      font-size: 24px;
      letter-spacing: 0;
      overflow-wrap: anywhere;
    }}
    .summary-meta {{
      margin: 5px 0 0;
      color: var(--muted);
    }}
    .status {{
      display: inline-flex;
      align-items: center;
      justify-content: center;
      min-width: 88px;
      border-radius: 999px;
      padding: 5px 10px;
      color: #fff;
      font-size: 12px;
      font-weight: 700;
      text-transform: uppercase;
      white-space: nowrap;
    }}
    .success {{ background: var(--success); }}
    .failure {{ background: var(--failure); }}
    .running {{ background: var(--running); }}
    .unknown {{ background: var(--unknown); }}
    .build-list {{
      background: var(--panel);
      border: 1px solid var(--line);
      border-radius: 8px;
      overflow: hidden;
      box-shadow: 0 1px 2px rgba(23, 32, 42, 0.05);
    }}
    .build {{
      display: grid;
      grid-template-columns: 120px minmax(0, 1fr) minmax(220px, auto);
      gap: 16px;
      padding: 15px 18px;
      border-bottom: 1px solid var(--line);
      align-items: start;
    }}
    .build:last-child {{ border-bottom: 0; }}
    .build-number {{
      font-weight: 700;
    }}
    .meta {{
      color: var(--muted);
      font-size: 14px;
      overflow-wrap: anywhere;
    }}
    .commit {{
      font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
    }}
    .artifact-list {{
      display: flex;
      flex-wrap: wrap;
      justify-content: flex-end;
      gap: 8px;
      min-width: 0;
    }}
    a {{
      color: var(--link);
      text-decoration: none;
      font-weight: 600;
    }}
    a:hover {{ text-decoration: underline; }}
    .artifact {{
      border: 1px solid var(--line);
      border-radius: 6px;
      padding: 6px 8px;
      background: #fff;
      white-space: nowrap;
    }}
    .empty {{
      padding: 24px;
      color: var(--muted);
    }}
    @media (max-width: 820px) {{
      header {{ padding: 20px 16px; }}
      .layout {{
        grid-template-columns: 1fr;
      }}
      .branch-index {{
        border-right: 0;
        border-bottom: 1px solid var(--line);
      }}
      .index-header {{
        position: static;
      }}
      .branch-list {{
        flex-direction: row;
        overflow-x: auto;
        padding: 8px 8px 10px;
      }}
      .branch-button {{
        min-width: 190px;
      }}
      main {{
        padding: 18px 16px;
      }}
      .branch-summary {{
        flex-direction: column;
      }}
      .build {{
        grid-template-columns: 1fr;
        gap: 8px;
      }}
      .artifact-list {{
        justify-content: flex-start;
      }}
    }}
  </style>
</head>
<body>
  <header>
    <h1>{html.escape(title)}</h1>
    <p>Last updated {html.escape(generated_at)}</p>
  </header>
  <div class="layout">
    <aside class="branch-index" aria-label="Branch index">
      <div class="index-header">
        <p class="index-title">Branches</p>
        <p class="index-meta">{branch_count} branches, {build_count} retained builds</p>
      </div>
      <nav id="branch-list" class="branch-list"></nav>
    </aside>
    <main id="build-pane">
      <p class="empty">No builds have been published yet.</p>
    </main>
  </div>
  <script>
    const branches = {safe_branches};
    const publicUrl = {safe_public_url};

    function escapeHtml(value) {{
      return String(value ?? "").replace(/[&<>"']/g, (character) => ({{
        "&": "&amp;",
        "<": "&lt;",
        ">": "&gt;",
        '"': "&quot;",
        "'": "&#39;"
      }}[character]));
    }}

    function statusClass(status) {{
      const normalized = String(status || "UNKNOWN").toLowerCase();
      if (["failure", "failed", "unstable", "aborted"].includes(normalized)) return "failure";
      if (["running", "building"].includes(normalized)) return "running";
      if (normalized === "success") return "success";
      return "unknown";
    }}

    function formatSize(size) {{
      const units = ["B", "KB", "MB", "GB"];
      let value = Number(size || 0);
      for (const unit of units) {{
        if (value < 1024 || unit === units[units.length - 1]) {{
          return unit === "B" ? `${{Math.round(value)}} ${{unit}}` : `${{value.toFixed(1)}} ${{unit}}`;
        }}
        value /= 1024;
      }}
      return `${{size}} B`;
    }}

    function buildUrl(url, label, className = "") {{
      if (!url) return escapeHtml(label);
      return `<a${{className ? ` class="${{className}}"` : ""}} href="${{escapeHtml(url)}}">${{escapeHtml(label)}}</a>`;
    }}

    function demoBuildUrl(build) {{
      const path = `demos/build/${{encodeURIComponent(build.branchSlug)}}/${{encodeURIComponent(build.buildNumber)}}/`;
      return publicUrl ? `${{publicUrl}}/${{path}}` : path;
    }}

    function renderArtifacts(build) {{
      if (String(build.result).toUpperCase() !== "SUCCESS") {{
        return build.log
          ? `<a class="artifact" href="${{escapeHtml(build.log.path)}}">` +
            `Error Log <span class="meta">${{escapeHtml(formatSize(build.log.size))}}</span></a>`
          : '<span class="meta">Log unavailable</span>';
      }}
      const artifacts = build.artifacts || [];
      const links = artifacts.map((artifact) => (
        `<a class="artifact" href="${{escapeHtml(artifact.path)}}">` +
        `${{escapeHtml(artifact.name)}} <span class="meta">${{escapeHtml(formatSize(artifact.size))}}</span>` +
        "</a>"
      ));
      if (build.branchSlug && build.buildNumber) {{
        links.push(
          `<a class="artifact" href="${{escapeHtml(demoBuildUrl(build))}}">Demos</a>`
        );
      }}
      return links.length ? links.join("") : '<span class="meta">No artifact</span>';
    }}

    function renderBranch(branch) {{
      const builds = branch.builds || [];
      const latest = builds[0] || {{}};
      const latestStatus = latest.result || "UNKNOWN";
      const latestNumber = latest.buildNumber ?? "n/a";
      const visibleBuilds = builds.slice(0, 5);
      const buildRows = visibleBuilds.length ? visibleBuilds.map((build) => {{
        const shortCommit = build.commit ? String(build.commit).slice(0, 12) : "unknown";
        return `
          <article class="build">
            <div class="build-number">${{buildUrl(build.buildUrl, `#${{build.buildNumber ?? "n/a"}}`)}}</div>
            <div>
              <div>${{escapeHtml(build.result || "UNKNOWN")}} on ${{escapeHtml(build.builtAt || "unknown")}}</div>
              <div class="meta">Commit ${{buildUrl(build.commitUrl, shortCommit, "commit")}}</div>
            </div>
            <div class="artifact-list">${{renderArtifacts(build)}}</div>
          </article>
        `;
      }}).join("") : '<p class="empty">No builds for this branch.</p>';

      document.getElementById("build-pane").innerHTML = `
        <section class="branch-summary">
          <div>
            <h2>${{escapeHtml(branch.name)}}</h2>
            <p class="summary-meta">Latest build #${{escapeHtml(latestNumber)}} on ${{escapeHtml(latest.builtAt || "unknown")}}. Showing the last ${{visibleBuilds.length}} builds.</p>
          </div>
          <span class="status ${{statusClass(latestStatus)}}">${{escapeHtml(latestStatus)}}</span>
        </section>
        <section class="build-list">${{buildRows}}</section>
      `;

      document.querySelectorAll(".branch-button").forEach((button) => {{
        button.classList.toggle("selected", button.dataset.slug === branch.slug);
      }});
      if (location.hash !== `#${{branch.slug}}`) {{
        history.replaceState(null, "", `#${{branch.slug}}`);
      }}
    }}

    function renderBranchIndex() {{
      const list = document.getElementById("branch-list");
      list.innerHTML = branches.map((branch, index) => `
        <button class="branch-button" type="button" data-slug="${{escapeHtml(branch.slug)}}" data-index="${{index}}">
          <span class="branch-name" title="${{escapeHtml(branch.name)}}">${{escapeHtml(branch.name)}}</span>
          <span class="branch-count">${{(branch.builds || []).length}}</span>
        </button>
      `).join("");
      list.addEventListener("click", (event) => {{
        const button = event.target.closest(".branch-button");
        if (!button) return;
        renderBranch(branches[Number(button.dataset.index)]);
      }});
    }}

    renderBranchIndex();
    if (branches.length) {{
      const hashSlug = decodeURIComponent(location.hash.replace(/^#/, ""));
      renderBranch(branches.find((branch) => branch.slug === hashSlug) || branches[0]);
    }}
  </script>
</body>
</html>
"""
    (site_dir / "index.html").write_text(html_page, encoding="utf-8")


DEMO_THEME = Path(__file__).with_name("demo_site")
WEB_FONTS = REPO_ROOT / "project/emscripten/web-release/www/assets"


def demo_template(name):
    return (DEMO_THEME / name).read_text(encoding="utf-8")


def demo_styles(name, fonts):
    return demo_template("theme.css").replace("@@FONTS@@", fonts) + demo_template(name)


def demo_player_pages(source):
    # Keep the engine in its own document, in the same directory as its Wasm,
    # workers and local archives. Attach the bridge after Module is declared
    # and before the async Emscripten script can begin downloading archives.
    runner = (Path(source) / "boxedwine.html").read_bytes()
    runner, count = re.subn(rb'(<script\b[^>]*\bboxedwine-shell\.js[^>]*>\s*</script>)',
                            rb'\1<script src="../demo-bridge.js"></script>', runner, count=1)
    if not count and b'<script' in runner:
        raise ValueError(f"Missing boxedwine-shell.js script in {source}/boxedwine.html")
    # The existing graphics identity hashes boxedwine.html. Include the exact
    # runner's digest in its URL so the identity still covers the built HTML.
    name = "runner-" + hashlib.sha256(runner).hexdigest() + ".html"
    page = demo_template("player.html").replace("@@NIGHT@@", demo_template("night.html"))
    return page.replace("@@RUNTIME@@", name).encode("utf-8"), name, runner


def demo_runtime_identity(source):
    runtime = webgl_build_identity.runtime_identity(source)
    page, _, _ = demo_player_pages(source)
    runtime["boxedwine.html"] = {"bytes": len(page), "sha256": hashlib.sha256(page).hexdigest()}
    return runtime


def copy_demo_runner(source, target):
    copy_tree_contents(source, target, skip_zip=True)
    page, name, runner = demo_player_pages(source)
    (target / name).write_bytes(runner)
    (target / "boxedwine.html").write_bytes(page)


def write_demo_player(build_dir, branch, number, demos, identities):
    # A build has one pinned archive per root, identical across runner modes.
    roots = {}
    apps = {}
    by_root = next(iter(identities.values())) if identities else {}
    for demo in demos:
        root = demo["root"]
        if root in by_root:
            roots[root] = {**by_root[root]["filesystem"]["archive"],
                           "version": demo.get("filesystemVersion"), "base": demo.get("rootBase", "")}
        apps[demo["zip"]] = {**(demo.get("archive") or {}), "base": demo.get("archiveBase", ""),
                             **demo_presentation(demo)}
    config = {"branch": branch, "build": str(number), "roots": roots, "apps": apps}
    player = demo_template("player.js").replace("/*@@ARCHIVES@@*/{}", json.dumps(config))
    bridge = demo_template("cache.js") + "\n" + demo_template("bridge.js")
    (build_dir / "demo-player.js").write_text(player, encoding="utf-8")
    (build_dir / "demo-bridge.js").write_text("(() => {\n" + bridge + "\n})();\n", encoding="utf-8")
    (build_dir / "demo-player.css").write_text(demo_styles("player.css", "../../../fonts/"), encoding="utf-8")


def demo_display_fields(name, entry, defaults):
    # Existing server manifests may lack newer player and gallery metadata.
    # Only use presentation metadata from the example, never launch settings.
    fallback = defaults.get(name, {})
    return {k: entry.get(k, fallback.get(k))
            for k in ("type", "year", "genre", "displayTitle", "supportsController", "controllerSetup")}


def demo_presentation(demo):
    # Older titles include a year and graphics API. Keep those searchable.
    raw = demo["title"]
    match = re.search(r" \(((?:19|20)\d{2})\s*([^)]*)\)$", raw)
    name = raw[:match.start()] if match else raw
    return {
        "title": demo.get("displayTitle") or re.sub(r" (Demo|Trial)$", "", name) or raw,
        "year": demo.get("year") or (int(match[1]) if match else 0),
        "api": match[2] if match else "",
        "type": demo.get("type") or "Games",
        "supportsController": demo.get("supportsController") is True,
        "controllerSetup": demo.get("controllerSetup") or "",
        "genre": demo.get("genre"),
        "description": demo.get("description", ""),
    }


def render_demos_html(site_dir, branch, branch_slug, build_number, demos, runners):
    if re.fullmatch(r'PR-[1-9][0-9]*', branch_slug):
        return
    demos_dir = site_dir / "demos"
    cards = render_demo_cards(demos, lambda demo, mode: demo_launch_url(branch_slug, build_number, mode, demo), runners)
    page = render_demo_page(branch, build_number, demos, "../", "fonts/", cards)
    demos_dir.mkdir(parents=True, exist_ok=True)
    (demos_dir / "index.html").write_text(page, encoding="utf-8")


def render_build_demo_html(build_dir, branch, build_number, demos, runners):
    cards = render_demo_cards(demos, lambda demo, mode: build_demo_launch_url(mode, demo), runners)
    page = render_demo_page(branch, build_number, demos, "../../../../", "../../../fonts/", cards)
    (build_dir / "index.html").write_text(page, encoding="utf-8")
    # Share the same typefaces across branches, including PR builds.
    fonts = build_dir.parents[2] / "fonts"
    fonts.mkdir(parents=True, exist_ok=True)
    for name in ("DMSans400.woff2", "IBMPlexMono500.woff2", "dmsans-license.txt", "ibmplexmono-license.txt"):
        shutil.copy2(WEB_FONTS / name, fonts / name)


def render_demo_cards(demos, url_builder, runners):
    cards = []
    order = ("st-jit", "mt-jit", "st", "mt")
    choices = sorted(runners, key=lambda r: order.index(r["mode"]))
    for demo in sorted(demos, key=lambda item: demo_presentation(item)["title"].casefold()):
        image_url = demo.get("imageUrl") or f"images/{quote(demo['stem'], safe='')}.png"
        if demo.get("imageVersion"):
            image_url += "?v=" + demo["imageVersion"]
        display = demo_presentation(demo)
        title = html.escape(display["title"])
        category, year = display["type"], display["year"]
        controller = ' data-controller' if category == 'Games' and display["supportsController"] else ''
        meta = " · ".join(str(x) for x in (year, display["genre"] or category) if x)
        details = " · ".join(filter(None, (display["api"], demo["zip"],
                                            demo["program"] or "Select executable")))
        actions = "\n".join(
            f'            <a data-mode="{r["mode"]}" title="{html.escape(r["label"])}" '
            f'aria-label="{title} · {html.escape(r["label"])}" target="_blank" rel="noopener" '
            f'href="{html.escape(url_builder(demo, r["mode"]))}">{r["mode"].upper()}</a>'
            for r in choices
        )
        cards.append(f"""
        <article class="demo-card" data-category="{html.escape(category)}" data-year="{html.escape(str(year))}"{controller}>
          <div class="demo-thumbnail">
            <span aria-hidden="true">No preview</span>
            <img src="{html.escape(image_url)}" alt="{title} screenshot" loading="lazy" decoding="async">
          </div>
          <div class="demo-copy">
            <h2>{title}</h2>
            <p class="demo-meta">{html.escape(meta)}</p>
            <p class="demo-details">{html.escape(demo.get("description", ""))}</p>
            <p class="demo-details demo-files demo-meta">{html.escape(details)}</p>
          </div>
          <div class="actions">
{actions}
          </div>
        </article>""")
    return "\n".join(cards)


def render_demo_page(branch, build_number, demos, back_href, fonts, cards):
    versions = sorted({demo["filesystemVersion"] for demo in demos if demo.get("filesystemVersion")})
    fields = {
        "BRANCH": html.escape(branch), "NUMBER": html.escape(str(build_number)),
        "FS": " &middot; FS " + html.escape(", ".join(versions)) if versions else "",
        "REDIRECT": https_redirect_script(), "BACK": back_href, "CARDS": cards,
        "COUNT": f'{len(demos)} demo' + ('' if len(demos) == 1 else 's'),
        "NIGHT": demo_template("night.html"),
        "CSS": demo_styles("demos.css", fonts),
        "SCRIPT": demo_template("demos.js"),
    }
    return re.sub(r"@@([A-Z]+)@@", lambda m: fields[m[1]], demo_template("index.html"))


def demo_launch_url(branch_slug, build_number, mode, demo):
    params = [
        ("root", demo.get("root", DEFAULT_DEMO_ROOT_ZIP)),
        (demo.get("zipParam", "app"), demo["zip"]),
    ]
    launch_program, url_params = apply_demo_settings(
        demo["program"],
        demo.get("urlParams", []),
        demo.get("windowsVersion"),
        demo.get("directDrawRenderer"),
    )
    if launch_program:
        params.append(("p", launch_program))
    params.extend(url_params)
    params = published_asset_params(params, demo)
    if mode in demo.get("buildIdentities", {}):
        params = [(key, value) for key, value in params if key != "buildid"]
        params.append(("buildid", demo["buildIdentities"][mode]))
    query = "&".join(f"{quote(key, safe='')}={quote(value, safe='/:._-')}" for key, value in params)
    return f"build/{quote(branch_slug)}/{quote(str(build_number))}/{mode}/boxedwine.html?{query}"


def build_demo_launch_url(mode, demo):
    params = [
        ("root", demo.get("root", DEFAULT_DEMO_ROOT_ZIP)),
        (demo.get("zipParam", "app"), demo["zip"]),
    ]
    launch_program, url_params = apply_demo_settings(
        demo["program"],
        demo.get("urlParams", []),
        demo.get("windowsVersion"),
        demo.get("directDrawRenderer"),
    )
    if launch_program:
        params.append(("p", launch_program))
    params.extend(url_params)
    params = published_asset_params(params, demo)
    if mode in demo.get("buildIdentities", {}):
        params = [(key, value) for key, value in params if key != "buildid"]
        params.append(("buildid", demo["buildIdentities"][mode]))
    query = "&".join(f"{quote(key, safe='')}={quote(value, safe='/:._-')}" for key, value in params)
    return f"{mode}/boxedwine.html?{query}"


def published_asset_params(params, demo):
    if "archiveBase" not in demo:
        return params
    params = [(key, value) for key, value in params
              if key not in {"rootBase", "appBase", "overlayBase"}]
    assets = {key for key, value in params if value}
    params.append(("rootBase", demo["rootBase"]))
    for archive in ("app", "overlay"):
        if archive in assets:
            params.append((archive + "Base", demo["archiveBase"]))
    return params


def site_relative_asset_url(url, public_url):
    """Shorten same-origin assets while retaining explicit external locations."""
    asset, site = urlsplit(url), urlsplit(public_url)

    def origin(parts):
        return (parts.scheme, parts.hostname, parts.port or
                {"http": 80, "https": 443}.get(parts.scheme))

    if origin(asset) == origin(site) and not asset.path.startswith("//"):
        return asset._replace(scheme="", netloc="", path=asset.path or "/").geturl()
    return url


def published_demo_inputs(state_path, config_path, public_url, runners, *, root_url=None, commit=None):
    """Use server catalogue metadata and release pins; never open remote ZIPs locally."""
    state = json.loads(Path(state_path).read_text())
    if state.get("schemaVersion") != 1 or "archives" not in state:
        raise ValueError("Published demo inventory is missing")
    config = webgl_filesystem.load_config(Path(config_path))
    webgl_filesystem.verify_patch_series(config)
    profiles = [p for p in config["profiles"].values() if p["filename"] == DEFAULT_DEMO_ROOT_ZIP]
    if len(profiles) != 1:
        raise ValueError("Exactly one web filesystem release is required")
    profile = profiles[0]
    filename = profile["filename"]
    directory = profile.get("publication_directory", profile["filesystem_version"])
    root_url = root_url or f"https://boxedwine.org/v2/{quote(directory)}/{quote(filename)}"
    root_parts, public_parts = urlsplit(root_url), urlsplit(public_url)
    for parts in (root_parts, public_parts):
        if parts.scheme not in {"https", "http"} or not parts.netloc or parts.query or parts.fragment:
            raise ValueError("Published asset locations must be absolute HTTP(S) URLs without queries/fragments")
    if unquote(root_parts.path).split('/')[-2:] != [directory, filename]:
        raise ValueError("Filesystem URL must name the pinned publication directory and ZIP")
    root_base = site_relative_asset_url(root_url.rsplit('/', 1)[0] + '/', public_url)
    public_url = public_url.rstrip('/')
    archive_base = site_relative_asset_url(public_url + '/demos/apps/', public_url)
    manifest = demo_manifest_entries(state["demoManifest"])
    defaults = demo_manifest_entries(read_json(DEMO_THEME.parent / "demos.example.json", {}))
    demos = []
    for asset in state["archives"]:
        name = normalize_demo_root(asset["zip"], "")
        if name not in manifest:
            continue
        entry = manifest[name]
        old_root = normalize_demo_root(entry.get("root", entry.get("rootZip")), filename)
        if old_root not in {filename, FULL_DEMO_ROOT_ZIP, LEGACY_DEMO_ROOT_ZIP,
                            PREVIOUS_DEMO_ROOT_ZIP, PREVIOUS_GDI_ROOT_ZIP,
                            "boxedwine.2.zip", "boxedwine.gdi.2.zip"}:
            raise ValueError("Demo references an unpinned filesystem: " + old_root)
        renderer = entry.get("directDrawRenderer")
        if renderer is None and old_root.startswith('boxedwine.gdi.'):
            renderer = 'gdi'
        zip_param = entry.get("zipParam", asset["zipParam"])
        if zip_param not in {"app", "overlay"}:
            raise ValueError("Invalid demo ZIP parameter: " + str(zip_param))
        demos.append({"zip": name, "stem": Path(name).stem,
            **demo_display_fields(name, entry, defaults),
            "archive": asset.get("archive"), "filesystemVersion": profile["filesystem_version"],
            "title": entry.get("title") or title_from_zip(Path(name)),
            "description": entry.get("description", ""),
            "program": normalize_demo_program(entry.get("exe") or entry.get("program") or asset["program"]),
            "root": filename, "rootBase": root_base,
            "archiveBase": archive_base, "zipParam": zip_param,
            "directDrawRenderer": renderer,
            "windowsVersion": entry.get("windowsVersion", entry.get("winVersion")),
            "urlParams": normalize_demo_url_params(entry.get("urlParams", entry.get("extraParams"))),
            "imageUrl": public_url + '/' + quote(asset.get("imagePath", 'demos/images/' + Path(name).stem + '.png'), safe='/'),
            "imageVersion": asset.get("imageVersion")})
    dll = config["dlls"]["wined3d.dll"]
    filesystem = {"archive": {"bytes": profile["size"], "sha256": profile["sha256"]},
                  "webgl_wined3d": {"entry": webgl_build_identity.WINE_DLL,
                                    "bytes": dll["size"], "sha256": dll["sha256"]}}
    identities = {runner["mode"]: {filename: webgl_build_identity.build_identity(
        mode=runner["mode"], runtime=demo_runtime_identity(runner["source"]),
        filesystem=filesystem, commit=commit)} for runner in runners}
    return demos, identities, root_url


def update_published_demos(site_dir, branch, branch_slug, build_number, runners, keep,
                           demos, identities, root_url):
    """Publish runners and pages that reference shared archives already on the host."""
    demos = [{**demo, "buildIdentities": {mode: roots[demo["root"]]["id"]
              for mode, roots in identities.items()}} for demo in demos]
    build_dir = site_dir / 'demos/build' / branch_slug / str(build_number)
    if build_dir.exists():
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True)
    for runner in runners:
        target = build_dir / runner["mode"]
        copy_demo_runner(runner["source"], target)
        actual = webgl_build_identity.runtime_identity(target)
        if any(identity["runtime"] != actual for identity in identities[runner["mode"]].values()):
            raise ValueError("Demo runtime changed while copying")
    write_json(build_dir / 'graphics-builds.json', {"schema_version": 1, "builds": identities,
        "filesystemSource": {"url": root_url, "verification": "release-manifest"},
        "demoSource": "shared published archives"})
    write_demo_player(build_dir, branch, build_number, demos, identities)
    render_build_demo_html(build_dir, branch, build_number, demos, runners)
    prune_old_demo_builds(site_dir, branch_slug, keep)
    render_demos_html(site_dir, branch, branch_slug, build_number, demos, runners)


def demo_runners_from_args(args):
    runners = []
    for mode, label, attr in DEMO_RUNNER_SPECS:
        source = getattr(args, attr)
        if source:
            runners.append({"mode": mode, "label": label, "source": Path(source)})
    return runners


def discover_demos(demo_source):
    demo_source = Path(demo_source)
    if not demo_source.is_dir():
        raise FileNotFoundError(f"Demo source not found: {demo_source}")

    manifest = load_demo_manifest(demo_source)
    defaults = demo_manifest_entries(read_json(DEMO_THEME.parent / "demos.example.json", {}))
    has_manifest = (demo_source / "demos.json").is_file()
    available_zip_names = {path.name for path in demo_source.glob("*.zip")}
    default_root = (
        DEFAULT_DEMO_ROOT_ZIP
        if DEFAULT_DEMO_ROOT_ZIP in available_zip_names
        else FULL_DEMO_ROOT_ZIP
        if FULL_DEMO_ROOT_ZIP in available_zip_names
        else PREVIOUS_DEMO_ROOT_ZIP
        if PREVIOUS_DEMO_ROOT_ZIP in available_zip_names
        else LEGACY_DEMO_ROOT_ZIP
    )
    root_zip_names = {
        DEFAULT_DEMO_ROOT_ZIP.lower(),
        FULL_DEMO_ROOT_ZIP.lower(),
        LEGACY_DEMO_ROOT_ZIP.lower(),
    }
    for manifest_entry in manifest.values():
        root_name = manifest_entry.get("root", manifest_entry.get("rootZip"))
        if root_name:
            root_zip_names.add(normalize_demo_root(root_name, default_root).lower())

    demos = []
    for zip_path in sorted(demo_source.glob("*.zip"), key=lambda path: path.name.lower()):
        if has_manifest and zip_path.name not in manifest:
            continue
        if (
            zip_path.name.lower() in root_zip_names
            or zip_path.name.lower().startswith("boxedwine")
        ):
            continue
        manifest_entry = manifest.get(zip_path.name, {})
        asset = demo_archive_info(zip_path)
        program = manifest_entry.get("exe") or manifest_entry.get("program") or asset["program"]
        root = normalize_demo_root(
            manifest_entry.get("root", manifest_entry.get("rootZip")), default_root
        )
        renderer = manifest_entry.get("directDrawRenderer")
        if default_root in {DEFAULT_DEMO_ROOT_ZIP, FULL_DEMO_ROOT_ZIP} and root.lower() in {
            FULL_DEMO_ROOT_ZIP.lower(),
            LEGACY_DEMO_ROOT_ZIP.lower(), PREVIOUS_DEMO_ROOT_ZIP.lower(),
            PREVIOUS_GDI_ROOT_ZIP.lower(), "boxedwine.2.zip", "boxedwine.gdi.2.zip",
        }:
            if renderer is None and root.lower().startswith("boxedwine.gdi."):
                renderer = "gdi"
            root = default_root
        image_path = demo_source / "images" / f"{zip_path.stem}.png"
        image_version = hashlib.sha256(image_path.read_bytes()).hexdigest()[:12] if image_path.is_file() else None
        demos.append(
            {
                "zip": zip_path.name,
                **demo_display_fields(zip_path.name, manifest_entry, defaults),
                "archive": asset["archive"],
                "stem": zip_path.stem,
                "imageVersion": image_version,
                "title": manifest_entry.get("title") or title_from_zip(zip_path),
                "description": manifest_entry.get("description", ""),
                "program": normalize_demo_program(program),
                "root": root,
                "directDrawRenderer": renderer,
                "zipParam": asset["zipParam"],
                "windowsVersion": manifest_entry.get(
                    "windowsVersion", manifest_entry.get("winVersion")
                ),
                "urlParams": normalize_demo_url_params(
                    manifest_entry.get("urlParams", manifest_entry.get("extraParams"))
                ),
            }
        )
    return demos


def validate_demo_root_zips(demo_source, demos, config_path=DEFAULT_DEMO_ROOT_CONFIG):
    demo_source = Path(demo_source)
    config = webgl_filesystem.load_config(Path(config_path))
    webgl_filesystem.verify_patch_series(config)

    profiles_by_filename = {}
    for profile_name, profile in config["profiles"].items():
        filename = profile["filename"]
        if filename in profiles_by_filename:
            raise webgl_filesystem.ValidationError(
                f"multiple filesystem profiles use filename {filename}"
            )
        profiles_by_filename[filename] = profile_name

    reports = {}
    for root_zip_name in sorted({demo["root"] for demo in demos}, key=str.lower):
        root_zip = demo_source / root_zip_name
        if not root_zip.is_file():
            raise FileNotFoundError(f"Demo root ZIP not found: {root_zip}")
        profile_name = profiles_by_filename.get(root_zip_name)
        if profile_name is None:
            raise webgl_filesystem.ValidationError(
                f"Demo root ZIP is not declared in {config_path}: {root_zip_name}"
            )
        reports[root_zip_name] = webgl_filesystem.validate_archive(
            root_zip,
            config,
            profile_name,
        )
    return reports


def demo_build_identities(demo_source, runners, root_reports, *, commit=None):
    roots = {}
    for name, report in root_reports.items():
        value = webgl_build_identity.root_identity(Path(demo_source) / name)
        if value["archive"]["sha256"] != report["archive"]["sha256"]:
            raise ValueError(f"Demo root changed after validation: {name}")
        if value["webgl_wined3d"]["sha256"] != report["dlls"]["wined3d.dll"]["sha256"]:
            raise ValueError(f"Demo WineD3D changed after validation: {name}")
        roots[name] = value
    result = {}
    for runner in runners:
        runtime = demo_runtime_identity(runner["source"])
        result[runner["mode"]] = {name: webgl_build_identity.build_identity(
            mode=runner["mode"], runtime=runtime, filesystem=value, commit=commit)
            for name, value in roots.items()}
    return result


def update_demos(
    site_dir,
    branch,
    branch_slug,
    build_number,
    demo_source,
    runners,
    keep,
    *,
    demos=None,
    build_identities=None,
):
    demo_source = Path(demo_source)
    if not demo_source.exists():
        return

    if demos is None:
        demos = discover_demos(demo_source)
    if build_identities is not None:
        demos = [{**demo, "buildIdentities": {
            runner["mode"]: build_identities[runner["mode"]][demo["root"]]["id"]
            for runner in runners}} for demo in demos]

    demos_dir = site_dir / "demos"
    apps_dir = demos_dir / "apps"
    images_dir = demos_dir / "images"
    apps_dir.mkdir(parents=True, exist_ok=True)
    images_dir.mkdir(parents=True, exist_ok=True)

    same_apps_dir = demo_source.resolve() == apps_dir.resolve()
    if not same_apps_dir:
        for old_zip in apps_dir.glob("*.zip"):
            old_zip.unlink()
        for zip_path in demo_source.glob("*.zip"):
            shutil.copy2(zip_path, apps_dir / zip_path.name)
        # Disc demos reference this shared directory through cdromBase. Keep the
        # original media here, without another copy for each build or runner.
        for iso_path in demo_source.glob("*.iso"):
            shutil.copy2(iso_path, apps_dir / iso_path.name)

    source_images_dir = demo_source / "images"
    if source_images_dir.exists():
        for image_path in source_images_dir.glob("*.png"):
            shutil.copy2(image_path, images_dir / image_path.name)

    build_dir = demos_dir / "build" / branch_slug / str(build_number)
    if build_dir.exists():
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True, exist_ok=True)

    demo_root_zips = sorted({demo["root"] for demo in demos}, key=str.lower)
    for root_zip_name in demo_root_zips:
        root_zip = apps_dir / root_zip_name
        if not root_zip.exists():
            raise FileNotFoundError(f"Demo root ZIP not found: {root_zip}")
        shutil.copy2(root_zip, build_dir / root_zip_name)

    for runner in runners:
        copy_demo_runner(runner["source"], build_dir / runner["mode"])
    build_images_dir = build_dir / "images"
    build_images_dir.mkdir(parents=True, exist_ok=True)
    for demo in demos:
        image_path = images_dir / f"{demo['stem']}.png"
        if image_path.exists():
            link_or_copy(image_path, build_images_dir / image_path.name)
    for root_zip_name in demo_root_zips:
        root_zip = build_dir / root_zip_name
        for runner in runners:
            link_or_copy(root_zip, build_dir / runner["mode"] / root_zip_name)
    for demo in demos:
        app_zip = apps_dir / demo["zip"]
        if app_zip.exists():
            preserved_app = build_dir / demo["zip"]
            shutil.copy2(app_zip, preserved_app)
            for runner in runners:
                link_or_copy(preserved_app, build_dir / runner["mode"] / demo["zip"])

    if build_identities is not None:
        # Check the actual launch files before publishing their identity map.
        for runner in runners:
            runtime_dir = build_dir / runner["mode"]
            actual = webgl_build_identity.runtime_identity(runtime_dir)
            for root_name, identity in build_identities[runner["mode"]].items():
                if actual != identity["runtime"]:
                    raise ValueError(f"Demo runtime changed while copying: {runner['mode']}")
                if webgl_build_identity.root_identity(runtime_dir / root_name) != identity["filesystem"]:
                    raise ValueError(f"Demo root changed while copying: {root_name}")
        write_json(build_dir / "graphics-builds.json", {"schema_version": 1, "builds": build_identities})

    write_demo_player(build_dir, branch, build_number, demos, build_identities)
    render_build_demo_html(build_dir, branch, build_number, demos, runners)
    prune_old_demo_builds(site_dir, branch_slug, keep)
    render_demos_html(site_dir, branch, branch_slug, build_number, demos, runners)


def render_builds(builds, public_url=""):
    if not builds:
        return "<p class=\"empty\">No builds for this branch.</p>"

    rendered = []
    for build in builds[:5]:
        commit = build.get("commit", "")
        short_commit = commit[:12] if commit else "unknown"
        commit_html = html.escape(short_commit)
        if build.get("commitUrl"):
            commit_html = f"<a class=\"commit\" href=\"{html.escape(build['commitUrl'])}\">{commit_html}</a>"

        build_link = f"#{html.escape(str(build.get('buildNumber', 'n/a')))}"
        if build.get("buildUrl"):
            build_link = f"<a href=\"{html.escape(build['buildUrl'])}\">{build_link}</a>"

        successful = str(build.get("result", "")).upper() == "SUCCESS"
        artifacts = []
        for artifact in build.get("artifacts", []) if successful else []:
            artifacts.append(
                f"<a class=\"artifact\" href=\"{html.escape(artifact['path'])}\">"
                f"{html.escape(artifact['name'])} <span class=\"meta\">{html.escape(format_size(artifact.get('size', 0)))}</span>"
                "</a>"
            )
        if not successful and build.get("log"):
            log = build["log"]
            artifacts.append(
                f"<a class=\"artifact\" href=\"{html.escape(log['path'])}\">"
                f"Error Log <span class=\"meta\">{html.escape(format_size(log.get('size', 0)))}</span>"
                "</a>"
            )
        elif successful and build.get("branchSlug") and build.get("buildNumber"):
            demo_href = secure_public_href(demo_build_path(build["branchSlug"], build["buildNumber"]), public_url)
            artifacts.append(
                f"<a class=\"artifact\" href=\"{html.escape(demo_href)}\">"
                "Demos</a>"
            )
        empty_label = "No artifact" if successful else "Log unavailable"
        artifact_html = "\n".join(artifacts) if artifacts else f"<span class=\"meta\">{empty_label}</span>"

        rendered.append(f"""
        <article class="build">
          <div class="build-number">{build_link}</div>
          <div>
            <div>{html.escape(build.get("result", "UNKNOWN"))} on {html.escape(build.get("builtAt", "unknown"))}</div>
            <div class="meta">Commit {commit_html}</div>
          </div>
          <div class="artifact-list">{artifact_html}</div>
        </article>
        """)
    return "\n".join(rendered)


def main():
    parser = argparse.ArgumentParser(description="Generate the public Boxedwine build status site.")
    parser.add_argument("--site-dir", required=True)
    parser.add_argument("--title", default="Boxedwine Builds")
    parser.add_argument("--branch", default=os.environ.get("BRANCH_NAME", "unknown"))
    parser.add_argument("--build-number", default=os.environ.get("BUILD_NUMBER", "0"))
    parser.add_argument("--result", default=os.environ.get("BUILD_RESULT", os.environ.get("currentBuild.currentResult", "SUCCESS")))
    parser.add_argument("--commit", default=os.environ.get("GIT_COMMIT", ""))
    parser.add_argument("--commit-url", default=os.environ.get("GIT_URL", ""))
    parser.add_argument("--build-url", default=os.environ.get("BUILD_URL", ""))
    parser.add_argument("--public-url", default=os.environ.get("BUILD_SITE_PUBLIC_URL", DEFAULT_PUBLIC_URL))
    parser.add_argument("--artifact", action="append", default=[])
    parser.add_argument("--log")
    parser.add_argument("--demo-source")
    parser.add_argument("--published-demo-state", type=Path,
                        help="server metadata snapshot; reference existing assets without downloading ZIPs")
    parser.add_argument("--demo-root-url", help="versioned filesystem URL (defaults to the release pin)")
    parser.add_argument("--single-threaded-dir")
    parser.add_argument("--multi-threaded-dir")
    parser.add_argument("--single-threaded-jit-dir")
    parser.add_argument("--multi-threaded-jit-dir")
    parser.add_argument(
        "--demo-root-config",
        default=DEFAULT_DEMO_ROOT_CONFIG,
        help="pinned Wine/WebGL filesystem manifest used to validate demo roots",
    )
    parser.add_argument(
        "--validate-demo-roots-only",
        action="store_true",
        help="validate roots referenced by demos.json and exit without changing the site",
    )
    parser.add_argument("--keep", type=int, default=5)
    parser.add_argument("--skip-prune-removed-demo-branches", action="store_true")
    parser.add_argument("--prune-only", action="store_true", help="refresh retention and the index without creating a build")
    args = parser.parse_args()

    if args.prune_only:
        site_dir = Path(args.site_dir)
        site_dir.mkdir(parents=True, exist_ok=True)
        prune_removed_demo_branches(site_dir)
        repair_pr_default_demos(site_dir)
        branches = load_builds(site_dir)
        built_at = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
        write_json(site_dir / "builds.json", {"generatedAt": built_at, "branches": branches})
        render_html(site_dir, branches, args.title, args.public_url)
        return

    successful = str(args.result).upper() == "SUCCESS"
    demo_runners = demo_runners_from_args(args) if successful else []
    discovered_demos = None
    build_identities = None
    if args.demo_source and args.published_demo_state:
        parser.error("Choose local demo archives or published demo metadata")
    if args.keep < 1:
        parser.error("--keep must be positive")
    if args.published_demo_state and demo_runners:
        try:
            discovered_demos, build_identities, root_url = published_demo_inputs(
                args.published_demo_state, args.demo_root_config, args.public_url, demo_runners,
                root_url=args.demo_root_url, commit=args.commit)
        except (OSError, ValueError, webgl_filesystem.ValidationError) as error:
            parser.exit(1, f"error: published demo metadata failed validation: {error}\n")
    if args.validate_demo_roots_only and not args.demo_source:
        parser.error("--validate-demo-roots-only requires --demo-source")
    if args.demo_source and (demo_runners or args.validate_demo_roots_only):
        try:
            discovered_demos = discover_demos(args.demo_source)
            root_reports = validate_demo_root_zips(
                args.demo_source,
                discovered_demos,
                args.demo_root_config,
            )
            if demo_runners and not args.validate_demo_roots_only:
                build_identities = demo_build_identities(args.demo_source, demo_runners,
                    root_reports, commit=args.commit)
                for demo in discovered_demos:
                    demo["filesystemVersion"] = root_reports[demo["root"]]["filesystem_version"]
        except (
            OSError,
            ValueError,
            zipfile.BadZipFile,
            webgl_filesystem.ValidationError,
        ) as error:
            parser.exit(1, f"error: demo root validation failed: {error}\n")
        for root_name, report in root_reports.items():
            print(
                f"Validated demo root {root_name}: "
                f"{report['archive']['size']} bytes, "
                f"SHA-256 {report['archive']['sha256']}"
            )
        if not root_reports:
            print("No demos reference a filesystem root.")
    if args.validate_demo_roots_only:
        return

    site_dir = Path(args.site_dir)
    site_dir.mkdir(parents=True, exist_ok=True)

    branch_slug = slugify(args.branch)
    branch_dir = site_dir / "branches" / branch_slug
    build_dir = branch_dir / "builds" / str(args.build_number)
    if build_dir.exists():
        shutil.rmtree(build_dir)
    build_dir.mkdir(parents=True, exist_ok=True)

    artifacts = copy_artifacts(args.artifact, build_dir) if successful else []
    log = copy_log(args.log, build_dir)
    built_at = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    commit_url = ""
    if args.commit and args.commit_url:
        repo_url = args.commit_url[:-4] if args.commit_url.endswith(".git") else args.commit_url
        commit_url = f"{repo_url}/commit/{args.commit}"

    write_json(branch_dir / "branch.json", {"name": args.branch, "slug": branch_slug})
    write_json(
        build_dir / "build.json",
        {
            "branch": args.branch,
            "branchSlug": branch_slug,
            "buildNumber": int(args.build_number) if str(args.build_number).isdigit() else args.build_number,
            "result": args.result,
            "commit": args.commit,
            "commitUrl": commit_url,
            "buildUrl": args.build_url,
            "builtAt": built_at,
            "artifacts": artifacts,
            "log": log,
        },
    )

    if args.published_demo_state and demo_runners:
        update_published_demos(site_dir, args.branch, branch_slug, args.build_number,
                              demo_runners, args.keep, discovered_demos, build_identities, root_url)
    elif args.demo_source and demo_runners:
        update_demos(
            site_dir,
            args.branch,
            branch_slug,
            args.build_number,
            args.demo_source,
            demo_runners,
            args.keep,
            demos=discovered_demos,
            build_identities=build_identities,
        )

    if not args.skip_prune_removed_demo_branches:
        prune_removed_demo_branches(site_dir)
    repair_pr_default_demos(site_dir)
    prune_old_builds(branch_dir, args.keep)
    branches = load_builds(site_dir)
    write_json(site_dir / "builds.json", {"generatedAt": built_at, "branches": branches})
    render_html(site_dir, branches, args.title, args.public_url)


if __name__ == "__main__":
    main()
