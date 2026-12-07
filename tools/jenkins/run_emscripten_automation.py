#!/usr/bin/env python3
"""Replay the native app suite in headless Chrome, including installer phases."""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
import hashlib
import io
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import os
import platform
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import urlencode, unquote, urlparse
from urllib.request import urlopen
import xml.etree.ElementTree as ET
import zipfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(REPO / 'tools/testing/wine'))
from wineGraphicsBrowser import find_chrome, build_chrome_command, _terminate_process_tree, _worker_error_observer_script
from windows_process_job import contain_process_tree, terminate_children

TARGETS = {
    'st': 'Automation', 'mt': 'AutomationMultiThreaded',
    'jit': 'AutomationJit', 'mtjit': 'AutomationMultiThreadedJit',
}
PHASES = ('Install', 'Install2', 'Play')
PROFILE_CLEANUP_TIMEOUT_SECONDS = 30


def app_targets(manifest, app):
    requested = manifest.get('app_settings', {}).get(app, {}).get('targets', list(TARGETS))
    if (not isinstance(requested, list) or not requested
            or any(not isinstance(target, str) or target not in TARGETS for target in requested)
            or len(set(requested)) != len(requested)):
        raise ValueError(f'{app}: targets must be a nonempty list of unique st, mt, jit or mtjit names')
    return [target for target in TARGETS if target in requested]


def graphics_profile(settings):
    profiles = settings.get('profiles', {})
    if not profiles:
        return None
    key = sys.platform + '-' + platform.machine().lower()
    profile = os.environ.get('BOXEDWINE_AUTOMATION_GRAPHICS_PROFILE') or profiles.get(key) or profiles.get(sys.platform)
    if not profile or not re.fullmatch(r'[a-z0-9-]+', profile):
        raise ValueError('No qualified graphics profile for ' + key)
    return profile


def selected_profiles(manifest):
    return {app: graphics_profile(settings) for app, settings in manifest.get('app_settings', {}).items()
            if settings.get('profiles')}


def automation_browser_command(chrome, profile, url, graphics, *, higher_renderer_memory_limit=False):
    command = build_chrome_command(chrome, profile, url, headless=True)
    if sys.platform == 'win32':
        # An owned loopback endpoint lets Chrome close its databases normally.
        command[-1:-1] = ['--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1']
    if graphics == 'opengl' and sys.platform.startswith('linux'):
        # SwiftShader cannot load Movies within its interpreter time budget.
        command[-1:-1] = ['--enable-gpu', '--use-gl=angle', '--use-angle=gl']
    if higher_renderer_memory_limit and sys.platform.startswith('linux'):
        # Large installer/game handoffs can exceed Chromium's 8 GiB Linux
        # renderer data limit. Opt in per app without changing the sandbox.
        command[-1:-1] = ['--enable-features=HigherRendererMemoryLimit']
    return command


def load_manifest(path):
    manifest = json.loads(path.read_text())
    if 'filesystem_properties' in manifest:
        # Match desktop installation flows (Gecko/file associations included),
        # with one release pin shared by the native and browser suites.
        properties = path.parent / manifest['filesystem_properties']
        pin = dict(line.split('=', 1) for line in properties.read_text().splitlines()
                   if line and not line.startswith('#'))
        manifest['filesystem'] = dict(url=pin['url'], sha256=pin['sha256'], size=int(pin['size']))
    return manifest


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def download(pin, path):
    def matches(candidate):
        return candidate.is_file() and candidate.stat().st_size == pin['size'] and digest(candidate) == pin['sha256']
    if matches(path):
        return
    temporary = path.with_suffix('.download')
    for attempt in range(3):
        try:
            with urlopen(pin['url'], timeout=60) as source, temporary.open('wb') as out:
                shutil.copyfileobj(source, out)
            if not matches(temporary):
                raise ValueError('download size/SHA-256 mismatch: ' + pin['url'])
            temporary.replace(path)
            return
        except Exception:
            temporary.unlink(missing_ok=True)
            if attempt == 2:
                raise
            time.sleep(5)


def parse_launch(text, app, phase):
    lines = text.splitlines()
    if len(lines) < 2:
        raise ValueError(f'{app}/{phase}: missing working directory or executable')
    options, args = lines[2:], []
    if 'ARGS' in options:
        index = options.index('ARGS')
        options, args = options[:index], options[index + 1:]
    # Fail closed when the native runner gains options this harness has not
    # qualified. Pass these through verbatim, including affinity and overrides.
    allowed = {'-resolution', '-bpp', '-cpuAffinity', '-env', '-ddrawOverride'}
    index = 0
    while index < len(options):
        if options[index] == '-forceRelativeMouse':
            index += 1
        elif options[index] in allowed and index + 1 < len(options):
            index += 2
        else:
            raise ValueError(f'{app}/{phase}: unsupported emulator options {options}')
    return dict(cwd=lines[0], program=lines[1], options=options, args=args,
                script=f'/automation/{phase.lower()}/script.txt')


def automation_registry(data):
    text = data.decode('utf-8')
    section = r'[Software\\Wine\\Direct3D]'
    start = text.find(section)
    if start >= 0:
        end = text.find('\n[', start + len(section))
        end = len(text) if end < 0 else end
        body = text[start:end]
        body = re.sub(r'^"(?:VideoMemorySize|DirectDrawRenderer|renderer)"=.*\n?', '', body, flags=re.M)
        body = body.rstrip() + '\n"VideoMemorySize"="256"\n"DirectDrawRenderer"="gdi"\n"renderer"="gdi"\n'
        text = text[:start] + body + text[end:]
    else:
        text += '\n' + section + '\n"VideoMemorySize"="256"\n"DirectDrawRenderer"="gdi"\n"renderer"="gdi"\n'
    return text.encode('utf-8')


def prepare(cache, manifest):
    cache.mkdir(parents=True, exist_ok=True)
    assets, filesystem = cache / 'automation-assets.zip', cache / 'filesystem.zip'
    download(manifest['assets'], assets)
    download(manifest['filesystem'], filesystem)
    launches = {}
    with zipfile.ZipFile(assets) as source, zipfile.ZipFile(filesystem) as root:
        archived_apps = sorted({n.split('/')[2] for n in source.namelist() if n.startswith('automation/scripts/') and n.count('/') > 3})
        apps = sorted(manifest['apps'])
        # The shared archive also carries explicitly classified native-only
        # games. Validate its complete inventory, but prepare only browser apps.
        if archived_apps != sorted(apps + manifest.get('native_only_apps', [])):
            raise ValueError('asset suite differs from the pinned app list')
        registry = automation_registry(root.read('home/username/.wine/user.reg'))
        for app in apps:
            app_targets(manifest, app)
            prefix = f'automation/scripts/{app}/'
            settings = manifest.get('app_settings', {}).get(app, {})
            if 'wine_debug' in settings and (not isinstance(settings['wine_debug'], str)
                    or any(c in settings['wine_debug'] for c in '\0\r\n')):
                raise ValueError(f'{app}: wine_debug must be a single-line string without NUL')
            graphics = settings.get('graphics', 'gdi')
            if graphics not in ('gdi', 'opengl'):
                raise ValueError('unsupported graphics mode: ' + graphics)
            if 'webgl_thread_canvas' in settings and type(settings['webgl_thread_canvas']) is not bool:
                raise ValueError('webgl_thread_canvas must be a boolean')
            if 'higher_renderer_memory_limit' in settings and type(settings['higher_renderer_memory_limit']) is not bool:
                raise ValueError('higher_renderer_memory_limit must be a boolean')
            profile = graphics_profile(settings)
            launches[app] = []
            with zipfile.ZipFile(cache / (app + '.zip'), 'w', zipfile.ZIP_DEFLATED) as overlay:
                # GL demos use the pinned filesystem's original GL registry.
                # The GDI suite's per-test registry must not disable WineD3D.
                if graphics == 'gdi':
                    overlay.writestr('home/username/.wine/user.reg', registry)
                for info in source.infolist():
                    if not info.filename.startswith(prefix) or info.is_dir():
                        continue
                    relative = info.filename[len(prefix):]
                    if relative in [phase + '.txt' for phase in PHASES] or relative == 'automation.properties':
                        continue
                    if relative == settings.get('overlay'):
                        # Preserve the original installed overlay's paths and
                        # bytes; do not embed a second copy inside the browser ZIP.
                        with zipfile.ZipFile(io.BytesIO(source.read(info))) as game:
                            for member in game.infolist():
                                if member.filename.startswith('/') or '..' in Path(member.filename).parts or '\\' in member.filename:
                                    raise ValueError('unsafe game overlay member: ' + member.filename)
                                overlay.writestr(member, game.read(member))
                        continue
                    if relative.startswith('files/'):
                        destination = relative
                    elif relative.split('/')[0] in ('install', 'install2', 'play', 'profiles'):
                        destination = 'automation/' + relative
                    else:
                        raise ValueError('unexpected app asset: ' + info.filename)
                    # Use the same packaged binaries, recordings, and references as native.
                    overlay.writestr(destination, source.read(info))
            for phase in PHASES:
                filename = prefix + phase + '.txt'
                if filename in source.namelist():
                    launch = parse_launch(source.read(filename).decode('utf-8'), app, phase)
                    recording = (f'profiles/{profile}/' if profile else '') + phase.lower() + '/script.txt'
                    if prefix + recording not in source.namelist():
                        raise ValueError('missing recording for ' + filename)
                    launch.update(script='/automation/' + recording, graphics=graphics)
                    if 'wine_debug' in settings:
                        launch['options'].extend(['-env', 'WINEDEBUG=' + settings['wine_debug']])
                    if 'webgl_thread_canvas' in settings:
                        launch['webgl_thread_canvas'] = settings['webgl_thread_canvas']
                    if 'higher_renderer_memory_limit' in settings:
                        launch['higher_renderer_memory_limit'] = settings['higher_renderer_memory_limit']
                    launches[app].append(dict(phase=phase.lower(), **launch))
            if not launches[app] or launches[app][-1]['phase'] != 'play':
                raise ValueError('missing Play.txt for ' + app)
    (cache / 'launches.json').write_text(json.dumps(launches, indent=2) + '\n')
    (cache / 'prepared.json').write_text(json.dumps(dict(manifest=manifest, profiles=selected_profiles(manifest), files={
        name: digest(cache / name) for name in ['launches.json', 'filesystem.zip', *[app + '.zip' for app in apps]]
    }), indent=2) + '\n')
    return launches


def read_prepared(cache, manifest):
    prepared = json.loads((cache / 'prepared.json').read_text())
    if prepared['manifest'] != manifest:
        raise ValueError('prepared assets use a different manifest; run --prepare-only')
    if prepared.get('profiles', {}) != selected_profiles(manifest):
        raise ValueError('prepared assets use different graphics profiles; run --prepare-only')
    for name, expected in prepared['files'].items():
        if Path(name).name != name or digest(cache / name) != expected:
            raise ValueError('prepared asset changed: ' + name)
    return json.loads((cache / 'launches.json').read_text())


def reuse_prepared(cache, manifest):
    """Share verified assets between queued cases on one worker, rebuilding stale caches."""
    try:
        return read_prepared(cache, manifest)
    except (OSError, ValueError, KeyError) as error:
        print(f'Preparing automation assets: {error}', flush=True)
        return prepare(cache, manifest)


class AutomationServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, build, cache, app, port):
        self.build, self.cache, self.app = build, cache, app
        self.archives = {name: dict(size=path.stat().st_size, sha256=digest(path))
                         for name, path in {'filesystem.zip': cache / 'filesystem.zip',
                                            'app.zip': cache / (app + '.zip')}.items()}
        self.completed = threading.Event()
        self.finishing = False
        self.attempt = 0
        self.token = None
        self.client = ''
        self.result = None
        self.lock = threading.Lock()
        self.next_page = threading.Condition(self.lock)
        super().__init__(('127.0.0.1', port), Handler)

    def phase(self, launch, output):
        output.mkdir(parents=True)
        token = secrets.token_hex(16)
        config = dict(launch, token=token, archives=self.archives)
        client = (HERE / 'emscripten-automation-client.js').read_text().replace('AUTOMATION_CONFIG', json.dumps(config))
        parameters = dict(root='filesystem', overlay='app', storage='indexeddb', storageKey='automation', phase=token)
        if launch.get('webgl_thread_canvas') is False:
            # This controls the Emscripten host, not Wine's guest environment.
            # The shell's em-env parser requires literal colon delimiters and
            # URL-encoded outer quotes.
            parameters['em-env'] = '"BOXEDWINE_WEBGL_THREAD_CANVAS:0"'
        query = urlencode(parameters, safe=':')
        launch_url = f'http://127.0.0.1:{self.server_port}/boxedwine.html?{query}'
        (output / 'launch.json').write_text(json.dumps(dict(launch,
            client_sha256=hashlib.sha256(client.encode()).hexdigest()), indent=2) + '\n')
        # Result handlers may already be waiting to navigate. Publish only after
        # the configuration, URL and diagnostics for this phase are all ready.
        with self.next_page:
            self.output, self.token, self.client, self.launch_url = output, token, client, launch_url
            self.result = None
            self.completed.clear()
            self.finishing = False
            self.next_page.notify_all()

    def finish(self):
        with self.next_page:
            self.finishing = True
            # A delayed acknowledgement must not navigate into a fresh retry.
            self.attempt += 1
            self.next_page.notify_all()


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(args[2].build), **kwargs)

    def log_message(self, *args):
        pass

    def end_headers(self):
        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')
        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')
        self.send_header('Cache-Control', 'no-store')
        super().end_headers()

    def do_GET(self):
        path = urlparse(self.path).path
        if path == '/boxedwine.js':
            file = self.server.build / 'boxedwine.js'
            if not file.is_file():
                self.send_error(404, 'File not found')
                return
            # Pthread errors can reach the page as an opaque Event. Retain the
            # original worker stack in chrome.log before Emscripten forwards it.
            data = _worker_error_observer_script().encode() + file.read_bytes()
            self.send_response(200)
            self.send_header('Content-Type', 'text/javascript')
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif path == '/boxedwine-shell.js':
            with self.server.lock:
                client = self.server.client
            data = (self.server.build / 'boxedwine-shell.js').read_bytes() + b'\n' + client.encode()
            self.send_response(200)
            self.send_header('Content-Type', 'text/javascript')
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif path in ('/filesystem.zip', '/app.zip'):
            file = self.server.cache / ('filesystem.zip' if path == '/filesystem.zip' else self.server.app + '.zip')
            self.send_response(200)
            self.send_header('Content-Type', 'application/zip')
            self.send_header('Content-Length', str(file.stat().st_size))
            self.end_headers()
            with file.open('rb') as source:
                shutil.copyfileobj(source, self.wfile)
        else:
            super().do_GET()

    def do_POST(self):
        with self.server.lock:
            token = self.server.token
            attempt = self.server.attempt
        prefix = '/automation/' + (token or '') + '/'
        if token is None or not self.path.startswith(prefix):
            # The SDK --emrun hooks are still present; this harness waits for
            # onExit and the filesystem flush, rather than that earlier exit.
            self.send_error(404)
            return
        suffix = self.path[len(prefix):]
        size = int(self.headers.get('Content-Length', '0'))
        if size > 64 * 1024 * 1024:
            self.send_error(413)
            return
        data = self.rfile.read(size)
        with self.server.lock:
            # Reading the body can block while the runner advances or retries.
            if token != self.server.token or attempt != self.server.attempt or self.server.finishing:
                self.send_error(404)
                return
            if suffix == 'log':
                with (self.server.output / 'console.log').open('a', encoding='utf-8') as out:
                    out.write('\n'.join(json.loads(data)) + '\n')
            elif suffix == 'result':
                self.server.result = json.loads(data)
                self.server.completed.set()
            elif suffix.startswith('file/') and unquote(suffix[5:]) in ('failed.bmp', 'failed_diff.bmp', 'failed-screen.bmp'):
                (self.server.output / unquote(suffix[5:])).write_bytes(data)
            else:
                self.send_error(400)
                return
        self.send_response(200)
        response = b''
        if suffix == 'result':
            # Keep one browser and one tab throughout installation and playback.
            # Relaunching a forcibly closed profile may restore the previous tab
            # alongside the new one, running two guests against the same root.
            with self.server.next_page:
                self.server.next_page.wait_for(lambda: self.server.token != token or self.server.finishing
                                               or self.server.attempt != attempt, timeout=60)
                url = (self.server.launch_url if self.server.token != token and not self.server.finishing
                       and self.server.attempt == attempt else None)
            response = json.dumps(dict(url=url)).encode()
            self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(response)))
        try:
            self.end_headers()
            self.wfile.write(response)
        except (BrokenPipeError, ConnectionResetError):
            # The final result is already received; Chrome may close before its
            # acknowledgement is written when the runner ends the attempt.
            if not self.server.finishing:
                raise


class BrowserLogMonitor:
    """A crashed renderer can leave the browser parent alive indefinitely."""

    def __init__(self, stream):
        self.stream = stream
        self.tail = ''

    def failure(self, launch_url):
        data = self.tail + self.stream.read()
        self.tail = data[-4096:]
        origin = urlparse(launch_url).netloc
        # Match Chromium's own sad-tab diagnostic, not application console text
        # or a GPU subprocess restarting. This browser has one automation tab.
        for match in re.finditer(r'^\[[^\]\r\n]+:(?:WARNING|ERROR):[^\]\r\n]*sad_tab\.cc:\d+\] Tab (Killed|Crashed): (https?://[^\s"\']+)', data, re.MULTILINE):
            if urlparse(match[2]).netloc == origin:
                return f'Chromium automation tab {match[1].lower()}: {match[2]}'
        return None


@contextmanager
def browser_profile(directory=None):
    # Chromium's Windows GPU cache still has MAX_PATH-sensitive components.
    # Deep Jenkins result paths can exceed that limit. Windows TEMP is on disk;
    # Unix keeps profiles in the workspace to avoid a small /tmp tmpfs.
    if sys.platform == 'win32':
        directory = None
    profile = tempfile.TemporaryDirectory(prefix='boxedwine-automation-', dir=directory)
    try:
        yield profile.name
    finally:
        # Windows can briefly retain profile handles after processes exit.
        # Retry only this owned profile, with a fixed bound;
        # a persistent cleanup failure must still fail the runner.
        deadline = time.monotonic() + PROFILE_CLEANUP_TIMEOUT_SECONDS
        while True:
            try:
                profile.cleanup()
                break
            except PermissionError:
                if sys.platform != 'win32' or time.monotonic() >= deadline:
                    raise
                time.sleep(0.25)


def request_browser_close(profile):
    """Send only Browser.close to this temporary profile's loopback endpoint.

    This small WebSocket request needs no additional Python dependencies. The
    job-object cleanup remains the fallback for an unresponsive/crashed browser.
    """
    try:
        port, path = (Path(profile) / 'DevToolsActivePort').read_text().splitlines()[:2]
        port = int(port)
        if not 0 < port < 65536 or not re.fullmatch(r'/devtools/browser/[A-Za-z0-9-]+', path):
            return False
        key = base64.b64encode(secrets.token_bytes(16)).decode('ascii')
        expected = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest())
        with socket.create_connection(('127.0.0.1', port), timeout=3) as connection:
            connection.sendall((f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n'
                                f'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n'
                                'Sec-WebSocket-Version: 13\r\n\r\n').encode('ascii'))
            response = b''
            deadline = time.monotonic() + 3
            while b'\r\n\r\n' not in response:
                if len(response) > 8192 or time.monotonic() >= deadline:
                    return False
                chunk = connection.recv(1024)
                if not chunk:
                    return False
                response += chunk
            lines = response.split(b'\r\n\r\n', 1)[0].split(b'\r\n')
            headers = dict(line.split(b':', 1) for line in lines[1:] if b':' in line)
            headers = {name.lower(): value.strip() for name, value in headers.items()}
            if lines[0].split()[1:2] != [b'101'] or headers.get(b'sec-websocket-accept') != expected:
                return False
            payload = b'{"id":1,"method":"Browser.close"}'
            mask = secrets.token_bytes(4)
            connection.sendall(bytes([0x81, 0x80 | len(payload)]) + mask +
                               bytes(value ^ mask[index % 4] for index, value in enumerate(payload)))
            # Keep the session alive until Chrome acknowledges or disconnects;
            # closing it immediately can discard the queued protocol command.
            connection.recv(4096)
            return True
    except (OSError, ValueError):
        return False


def run_app(chrome, build, cache, app, phases, output, port, timeout, retries):
    contain_process_tree()
    # One browser navigates through all phases. A later phase's requirement
    # must therefore be applied when the install browser first starts.
    higher_renderer_memory_limit = any(phase.get('higher_renderer_memory_limit', False) for phase in phases)
    server = AutomationServer(build, cache, app, port)
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    attempts = []
    try:
        for attempt in range(1, retries + 1):
            records = []
            attempts.append(records)
            # Keep IndexedDB and Chrome caches on the workspace filesystem.
            # /tmp can be a small tmpfs; concurrent browser profiles then consume
            # guest RAM and can lose their databases under storage pressure.
            output.mkdir(parents=True, exist_ok=True)
            with browser_profile(output) as profile:
                attempt_dir = output / f'attempt-{attempt}'
                attempt_dir.mkdir(parents=True)
                process = None
                with (attempt_dir / 'chrome.log').open('w') as log, \
                        (attempt_dir / 'chrome.log').open(errors='replace') as log_reader:
                    monitor = BrowserLogMonitor(log_reader)
                    try:
                        for launch in phases:
                            folder = attempt_dir / launch['phase']
                            server.phase(launch, folder)
                            start = time.monotonic()
                            if process is None:
                                command = automation_browser_command(chrome, Path(profile), server.launch_url,
                                        launch.get('graphics', 'gdi'),
                                        higher_renderer_memory_limit=higher_renderer_memory_limit)
                                (attempt_dir / 'browser-command.json').write_text(json.dumps(command, indent=2) + '\n')
                                process_options = dict(creationflags=subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP) if os.name == 'nt' else dict(start_new_session=True)
                                process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, **process_options)
                            failure = {}
                            while not server.completed.wait(0.25):
                                browser_error = monitor.failure(server.launch_url)
                                if browser_error:
                                    failure = dict(reason='renderer_terminated', browserErrors=[browser_error])
                                    break
                                if process.poll() is not None:
                                    failure = dict(reason='browser_exited', browserExitCode=process.returncode)
                                    break
                                if time.monotonic() - start > timeout:
                                    failure = dict(reason='phase_timeout')
                                    break
                            result = dict(server.result or failure, phase=launch['phase'], seconds=round(time.monotonic() - start, 2))
                            result['passed'] = (result.get('code') == 111 and 'syncError' in result
                                                and result['syncError'] is None and not result.get('browserErrors'))
                            records.append(result)
                            (folder / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
                            print(f'{build.name}/{app}/{launch["phase"]} attempt {attempt}: {result}', flush=True)
                            if not result['passed']:
                                break
                    finally:
                        server.finish()
                        if os.name == 'nt':
                            if process is not None and request_browser_close(profile):
                                try:
                                    process.wait(timeout=15)
                                except subprocess.TimeoutExpired:
                                    pass
                            terminate_children()
                            if process is not None:
                                process.wait(timeout=5)
                        elif process is not None:
                            _terminate_process_tree(process)
            if len(records) == len(phases) and all(r['passed'] for r in records):
                return dict(passed=True, attempts=attempts)
        return dict(passed=False, attempts=attempts)
    finally:
        server.shutdown()
        server.server_close()
        worker.join()


def write_results(output, results):
    (output / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    suite = ET.Element('testsuite', name='Emscripten automation', tests=str(len(results)),
                       failures=str(sum(not r['passed'] for r in results)))
    for result in results:
        case = ET.SubElement(suite, 'testcase', classname=result['target'], name=result['app'])
        if not result['passed']:
            ET.SubElement(case, 'failure', message='Browser automation failed').text = json.dumps(result['attempts'])
    ET.ElementTree(suite).write(output / 'junit.xml', encoding='utf-8', xml_declaration=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, default=HERE / 'emscripten-automation.json')
    parser.add_argument('--cache', type=Path, default=REPO / 'project/emscripten/automation-assets')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--prepare-only', action='store_true')
    cache_mode = parser.add_mutually_exclusive_group()
    cache_mode.add_argument('--prepared', action='store_true', help='verify and reuse assets from --prepare-only')
    cache_mode.add_argument('--reuse-prepared', action='store_true',
                            help='reuse verified assets, preparing them when missing, stale, or corrupt')
    parser.add_argument('--target', choices=TARGETS, action='append')
    parser.add_argument('--app', action='append')
    parser.add_argument('--chrome', type=Path)
    parser.add_argument('--port', type=int, default=0)
    parser.add_argument('--timeout', type=int, help='override the per-app phase timeout (default 900 seconds)')
    parser.add_argument('--retries', type=int, default=3)
    args = parser.parse_args()
    manifest = load_manifest(args.manifest)
    apps = manifest['apps']
    if args.app and set(args.app) - set(apps):
        parser.error('unknown app')
    if args.retries < 1 or (args.timeout is not None and args.timeout < 1):
        parser.error('retries and timeout must be positive')
    supported = {app: app_targets(manifest, app) for app in apps}
    selected_targets = list(dict.fromkeys(args.target or TARGETS))
    requested = [(target, app) for target in selected_targets for app in args.app or apps]
    excluded = [dict(target=target, app=app, reason='not enabled in app_settings.targets')
                for target, app in requested if target not in supported[app]]
    if not args.prepare_only and args.app and args.target and excluded:
        parser.error('disabled app/target combination: ' + ', '.join(
            f"{case['target']}/{case['app']}" for case in excluded))
    cases = [(target, app) for target, app in requested if target in supported[app]]
    if not args.prepare_only and not cases:
        parser.error('no enabled app/target combinations')
    prepare_assets = read_prepared if args.prepared else reuse_prepared if args.reuse_prepared else prepare
    launches = prepare_assets(args.cache.resolve(), manifest)
    if args.prepare_only:
        return 0
    if not args.output:
        parser.error('--output is required when running tests')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    chrome = find_chrome(args.chrome)
    builds = {target: REPO / 'project/emscripten/Build' / TARGETS[target]
              for target in selected_targets if any(case[0] == target for case in cases)}
    inputs = dict(manifest=manifest, chrome=str(chrome), builds={
        target: {name: digest(build / name) for name in ('boxedwine.js', 'boxedwine.wasm', 'boxedwine-shell.js')}
        for target, build in builds.items()
    }, excluded_cases=excluded)
    inputs['harness'] = {path.name: digest(path) for path in
                         (Path(__file__), HERE / 'emscripten-automation-client.js', HERE / 'windows_process_job.py')}
    (output / 'inputs.json').write_text(json.dumps(inputs, indent=2) + '\n')
    results = []
    for case in excluded:
        print(f"Excluded {case['target']}/{case['app']}: {case['reason']}", flush=True)
    for target, app in cases:
        result = run_app(chrome, builds[target], args.cache.resolve(), app, launches[app], output / target / app,
                         args.port, args.timeout or manifest.get('app_settings', {}).get(app, {}).get('timeout', 900), args.retries)
        results.append(dict(target=target, app=app, **result))
        write_results(output, results)
    return 0 if all(result['passed'] for result in results) else 1


if __name__ == '__main__':
    sys.exit(main())
