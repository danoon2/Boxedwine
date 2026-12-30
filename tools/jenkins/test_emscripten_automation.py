from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import errno
import io
from http.client import HTTPConnection, IncompleteRead
import json
from pathlib import Path
import tempfile
import sys
import threading
import time
import unittest
from unittest.mock import Mock, patch
from urllib.parse import parse_qs, urlparse
from urllib.request import Request, urlopen
import zipfile

import run_emscripten_automation as runner


class AutomationTests(unittest.TestCase):
    def test_3dmark2001_selects_the_worker_webgl_references(self):
        settings = runner.load_manifest(runner.HERE / 'emscripten-automation.json')['app_settings']['3dmark2001']
        for system, cpu, profile in [('linux', 'aarch64', 'webgl-asahi'),
                                     ('linux', 'x86_64', 'webgl-linux-x64'),
                                     ('darwin', 'arm64', 'webgl-metal'),
                                     ('win32', 'AMD64', 'webgl')]:
            with self.subTest(system=system, cpu=cpu), \
                    patch.dict(runner.os.environ, BOXEDWINE_AUTOMATION_GRAPHICS_PROFILE=''), \
                    patch.object(runner.sys, 'platform', system), \
                    patch.object(runner.platform, 'machine', return_value=cpu):
                self.assertEqual(runner.graphics_profile(settings), profile)

    def test_target_selection_requires_a_nonempty_unique_known_list(self):
        self.assertEqual(runner.app_targets({}, 'app'), ['st', 'mt', 'jit', 'mtjit'])
        manifest = dict(app_settings={'app': dict(targets=['jit', 'st'])})
        self.assertEqual(runner.app_targets(manifest, 'app'), ['st', 'jit'])
        for invalid in (None, [], 'st', ['unknown'], ['st', 'st'], [True], [['st']]):
            manifest['app_settings']['app']['targets'] = invalid
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, 'targets must be'):
                runner.app_targets(manifest, 'app')

    def test_cli_runs_only_enabled_combinations_and_records_exclusions(self):
        manifest = dict(apps=['limited', 'full'], app_settings={'limited': dict(targets=['st', 'jit'])})
        scenarios = [
            ([], {('st', 'limited'), ('jit', 'limited'), *[(t, 'full') for t in runner.TARGETS]}, 2),
            (['--app', 'limited'], {('st', 'limited'), ('jit', 'limited')}, 2),
            (['--target', 'mt'], {('mt', 'full')}, 1),
            (['--target', 'jit', '--target', 'jit'], {('jit', 'limited'), ('jit', 'full')}, 0),
        ]
        for arguments, expected, excluded_count in scenarios:
            with self.subTest(arguments=arguments), tempfile.TemporaryDirectory() as directory:
                repo = Path(directory)
                for name in runner.TARGETS.values():
                    build = repo / 'project/emscripten/Build' / name
                    build.mkdir(parents=True)
                    for filename in ('boxedwine.js', 'boxedwine.wasm', 'boxedwine-shell.js'):
                        (build / filename).write_bytes(b'fixture')
                output = repo / 'output'
                with patch.object(runner.sys, 'argv', ['runner', '--output', str(output), *arguments]), \
                        patch.object(runner, 'load_manifest', return_value=manifest), \
                        patch.object(runner, 'REPO', repo), \
                        patch.object(runner, 'prepare', return_value={app: [] for app in manifest['apps']}), \
                        patch.object(runner, 'find_chrome', return_value=Path('chrome')), \
                        patch.object(runner, 'run_app', return_value=dict(passed=True, attempts=[])) as run:
                    self.assertEqual(runner.main(), 0)
                results = json.loads((output / 'results.json').read_text())
                self.assertEqual({(r['target'], r['app']) for r in results}, expected)
                self.assertEqual(run.call_count, len(expected))
                inputs = json.loads((output / 'inputs.json').read_text())
                self.assertEqual(len(inputs['excluded_cases']), excluded_count)
                self.assertEqual(set(inputs['builds']), {target for target, app in expected})
                # Exclusions are input records, never successful JUnit cases.
                suite = runner.ET.parse(output / 'junit.xml').getroot()
                self.assertEqual(int(suite.attrib['tests']), len(expected))
                self.assertEqual({(case.attrib['classname'], case.attrib['name']) for case in suite}, expected)

    def test_cli_rejects_explicit_disabled_case_and_empty_selection_before_preparation(self):
        manifest = dict(apps=['limited'], app_settings={'limited': dict(targets=['st', 'jit'])})
        for arguments in (['--app', 'limited', '--target', 'mt'], ['--target', 'mt']):
            with self.subTest(arguments=arguments), \
                    patch.object(runner.sys, 'argv', ['runner', '--output', 'unused', *arguments]), \
                    patch.object(runner, 'load_manifest', return_value=manifest), \
                    patch.object(runner, 'prepare') as prepare, \
                    patch.object(runner, 'run_app') as run, \
                    patch.object(runner.sys, 'stderr', io.StringIO()), self.assertRaises(SystemExit) as error:
                runner.main()
            self.assertEqual(error.exception.code, 2)
            prepare.assert_not_called()
            run.assert_not_called()
        with patch.object(runner.sys, 'argv', ['runner', '--prepare-only', '--app', 'limited', '--target', 'mt']), \
                patch.object(runner, 'load_manifest', return_value=manifest), \
                patch.object(runner, 'prepare', return_value={'limited': []}) as prepare, \
                patch.object(runner, 'run_app') as run:
            self.assertEqual(runner.main(), 0)
        prepare.assert_called_once()
        run.assert_not_called()

    def test_shared_archive_prepares_browser_apps_and_excludes_native_only_apps(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            with zipfile.ZipFile(cache / 'automation-assets.zip', 'w') as z:
                z.writestr('automation/scripts/browser/Play.txt', '/files\ngame.exe\n')
                z.writestr('automation/scripts/browser/play/script.txt', 'DONE\n')
                # Native-only recordings need not use browser-supported options.
                z.writestr('automation/scripts/native/Play.txt', '/files\ngame.exe\n-native-only-option\n')
                z.writestr('automation/scripts/native/play/script.txt', 'DONE\n')
            with zipfile.ZipFile(cache / 'filesystem.zip', 'w') as z:
                z.writestr('home/username/.wine/user.reg', 'original registry')
            manifest = dict(assets={}, filesystem={}, apps=['browser'], native_only_apps=['native'])
            with patch.object(runner, 'download'):
                launches = runner.prepare(cache, manifest)
                self.assertEqual(set(launches), {'browser'})
                self.assertFalse((cache / 'native.zip').exists())
                self.assertEqual(runner.read_prepared(cache, manifest), launches)
                # Keep exact archive inventory validation: do not silently skip
                # an unclassified app, a missing app, or an overlapping entry.
                for apps, native in [(['browser'], []), (['browser', 'missing'], ['native']),
                                     (['browser'], ['native', 'missing']),
                                     (['browser', 'native'], ['native'])]:
                    with self.subTest(apps=apps, native=native), self.assertRaises(ValueError):
                        runner.prepare(cache, dict(manifest, apps=apps, native_only_apps=native))

    def test_wine_debug_is_per_app_and_preserves_assets_and_invalidates_cache(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            with zipfile.ZipFile(cache / 'automation-assets.zip', 'w') as z:
                for app in ('traced', 'unchanged'):
                    z.writestr(f'automation/scripts/{app}/files/game.exe', b'original-game')
                    for phase in ('Install', 'Play'):
                        z.writestr(f'automation/scripts/{app}/{phase}.txt',
                                   '/files\ngame.exe\n-env\nEXISTING=value\n')
                        z.writestr(f'automation/scripts/{app}/{phase.lower()}/script.txt', 'DONE\n')
            with zipfile.ZipFile(cache / 'filesystem.zip', 'w') as z:
                z.writestr('home/username/.wine/user.reg', 'original registry')
            manifest = dict(assets={}, filesystem={}, apps=['traced', 'unchanged'])
            with patch.object(runner, 'download'):
                original = runner.prepare(cache, manifest)
                with zipfile.ZipFile(cache / 'traced.zip') as z:
                    payload = {name: z.read(name) for name in z.namelist()}
                settings = dict(wine_debug='fixme-all,+timestamp,+seh,+loaddll')
                manifest['app_settings'] = {'traced': settings}
                with self.assertRaisesRegex(ValueError, 'different manifest'):
                    runner.read_prepared(cache, manifest)
                launches = runner.prepare(cache, manifest)
                self.assertEqual(launches['unchanged'], original['unchanged'])
                for launch, before in zip(launches['traced'], original['traced']):
                    expected = dict(before, options=before['options'] +
                                    ['-env', 'WINEDEBUG=' + settings['wine_debug']])
                    self.assertEqual(launch, expected)
                self.assertEqual(runner.read_prepared(cache, manifest), launches)
                with zipfile.ZipFile(cache / 'traced.zip') as z:
                    self.assertEqual({name: z.read(name) for name in z.namelist()}, payload)
                for invalid in (None, True, [], 'a\nb', 'a\rb', 'a\0b'):
                    settings['wine_debug'] = invalid
                    with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, 'wine_debug'):
                        runner.prepare(cache, manifest)

    def test_gl_overlay_preserves_game_and_selects_packaged_profile(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            game = io.BytesIO()
            with zipfile.ZipFile(game, 'w') as z:
                z.writestr('home/username/.wine/drive_c/game.exe', b'original-game')
                z.writestr('home/username/.wine/drive_c/SaveGame/', b'')
            with zipfile.ZipFile(cache / 'automation-assets.zip', 'w') as z:
                z.writestr('automation/scripts/app/files/game.zip', game.getvalue())
                z.writestr('automation/scripts/app/automation.properties', 'graphics=opengl\n')
                z.writestr('automation/scripts/app/Play.txt', '/files\ngame.exe\n-forceRelativeMouse\n-resolution\n1024x768\n-ddrawOverride\n/files\n')
                z.writestr('automation/scripts/app/profiles/test-gl/play/script.txt', 'DONE\n')
            with zipfile.ZipFile(cache / 'filesystem.zip', 'w') as z:
                z.writestr('home/username/.wine/user.reg', 'original registry')
            manifest = dict(assets={}, filesystem={}, apps=['app'], app_settings={'app':
                dict(graphics='opengl', webgl_thread_canvas=False, overlay='files/game.zip', profiles={'linux-x86_64': 'test-gl', 'linux-aarch64': 'other-gl'})})
            with patch.object(runner.sys, 'platform', 'linux'), patch.object(runner.platform, 'machine', return_value='x86_64'), \
                    patch.dict(runner.os.environ, {}, clear=True), patch.object(runner, 'download'):
                launches = runner.prepare(cache, manifest)
                launch, = launches['app']
                self.assertEqual(launch['script'], '/automation/profiles/test-gl/play/script.txt')
                self.assertEqual(launch['graphics'], 'opengl')
                self.assertIs(launch['webgl_thread_canvas'], False)
                self.assertEqual(launch['options'][0], '-forceRelativeMouse')
                self.assertEqual(launch['options'][-2:], ['-ddrawOverride', '/files'])
                self.assertEqual(runner.read_prepared(cache, manifest), launches)
                with patch.object(runner.platform, 'machine', return_value='aarch64'), self.assertRaisesRegex(ValueError, 'graphics profiles'):
                    runner.read_prepared(cache, manifest)
            with zipfile.ZipFile(cache / 'app.zip') as z:
                self.assertEqual(z.read('home/username/.wine/drive_c/game.exe'), b'original-game')
                self.assertTrue(z.getinfo('home/username/.wine/drive_c/SaveGame/').is_dir())
                self.assertNotIn('home/username/.wine/user.reg', z.namelist())
                self.assertNotIn('files/game.zip', z.namelist())

    def test_hardware_gpu_flags_are_limited_to_linux_gl_apps(self):
        with patch.object(runner, 'build_chrome_command', return_value=['chrome', 'url']), patch.object(runner.sys, 'platform', 'linux'):
            self.assertEqual(runner.automation_browser_command(None, None, 'url', 'gdi'), ['chrome', 'url'])
            self.assertEqual(runner.automation_browser_command(None, None, 'url', 'opengl'),
                             ['chrome', '--enable-gpu', '--use-gl=angle', '--use-angle=gl', 'url'])

    def test_renderer_memory_limit_is_opt_in_and_linux_only(self):
        for system in ('linux', 'win32', 'darwin'):
            for enabled in (False, True):
                with self.subTest(system=system, enabled=enabled), patch.object(runner.sys, 'platform', system):
                    command = runner.automation_browser_command(Path('chrome'), Path('profile'), 'url', 'opengl',
                            higher_renderer_memory_limit=enabled)
                    self.assertEqual('--enable-features=HigherRendererMemoryLimit' in command,
                                     enabled and system == 'linux')
                    self.assertEqual(command[-1], 'url')
                    self.assertNotIn('--no-sandbox', command)
                    self.assertNotIn('--disable-setuid-sandbox', command)

    def test_renderer_memory_setting_reaches_every_phase_and_invalidates_cache(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            with zipfile.ZipFile(cache / 'automation-assets.zip', 'w') as z:
                for phase in ('Install', 'Play'):
                    z.writestr(f'automation/scripts/app/{phase}.txt', '/files\napp.exe\n')
                    z.writestr(f'automation/scripts/app/{phase.lower()}/script.txt', 'DONE\n')
            with zipfile.ZipFile(cache / 'filesystem.zip', 'w') as z:
                z.writestr('home/username/.wine/user.reg', 'registry')
            settings = {'higher_renderer_memory_limit': True}
            manifest = dict(assets={}, filesystem={}, apps=['app'], app_settings={'app': settings})
            with patch.object(runner, 'download'):
                launches = runner.prepare(cache, manifest)
                self.assertEqual([p['higher_renderer_memory_limit'] for p in launches['app']], [True, True])
                self.assertEqual(runner.read_prepared(cache, manifest), launches)
                settings['higher_renderer_memory_limit'] = False
                with self.assertRaisesRegex(ValueError, 'different manifest'):
                    runner.read_prepared(cache, manifest)
                for invalid in (0, 1, 'false', None):
                    settings['higher_renderer_memory_limit'] = invalid
                    with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, 'must be a boolean'):
                        runner.prepare(cache, manifest)

    @contextmanager
    def phase_server(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            (base / 'filesystem.zip').write_bytes(b'filesystem')
            (base / 'app.zip').write_bytes(b'app')
            (base / 'boxedwine-shell.js').write_text('')
            server = runner.AutomationServer(base, base, 'app', 0)
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                server.phase(dict(phase='install'), base / 'install')
                yield server, base, f'http://127.0.0.1:{server.server_port}'
            finally:
                server.finish()
                server.shutdown()
                server.server_close()
                worker.join()

    def test_shared_canvas_option_reaches_host_environment_for_each_phase(self):
        with self.phase_server() as (server, base, origin):
            self.assertNotIn('em-env', parse_qs(urlparse(server.launch_url).query))
            for phase in ('play', 'retry'):
                server.phase(dict(phase=phase, webgl_thread_canvas=False), base / phase)
                self.assertEqual(parse_qs(urlparse(server.launch_url).query)['em-env'],
                                 ['"BOXEDWINE_WEBGL_THREAD_CANVAS:0"'])
                # The shell reads this delimiter before URL decoding values.
                self.assertIn('em-env=%22BOXEDWINE_WEBGL_THREAD_CANVAS:0%22', server.launch_url)

    def test_pthread_runtime_retains_worker_error_stacks(self):
        with self.phase_server() as (server, base, origin):
            runtime = b'var Module = {};\n// original runtime bytes\n'
            (base / 'boxedwine.js').write_bytes(runtime)
            with urlopen(origin + '/boxedwine.js?worker=1', timeout=5) as response:
                body = response.read()
                self.assertEqual(int(response.headers['Content-Length']), len(body))
                self.assertIn('javascript', response.headers['Content-Type'])
            self.assertTrue(body.endswith(runtime))
            self.assertIn(b'BOXEDWINE_WORKER_ERROR', body[:-len(runtime)])
            self.assertEqual((base / 'boxedwine.js').read_bytes(), runtime)

    def test_next_phase_is_not_visible_until_client_and_url_are_ready(self):
        with self.phase_server() as (server, base, origin), ThreadPoolExecutor() as pool:
            old_token, old_url = server.token, server.launch_url
            accepted, resume_result = threading.Event(), threading.Event()
            preparing, resume_prepare = threading.Event(), threading.Event()
            completed_set = server.completed.set
            read_text = Path.read_text

            def pause_result():
                completed_set()
                accepted.set()
                if not resume_result.wait(5):
                    raise TimeoutError('result handler was not released')

            def pause_prepare(path, *args, **kwargs):
                if path == runner.HERE / 'emscripten-automation-client.js':
                    preparing.set()
                    if not resume_prepare.wait(5):
                        raise TimeoutError('phase preparation was not released')
                return read_text(path, *args, **kwargs)

            def post_result():
                with urlopen(Request(origin + '/automation/' + old_token + '/result',
                                     data=b'{"code":111,"syncError":null}'), timeout=10) as response:
                    return json.load(response)

            with patch.object(server.completed, 'set', side_effect=pause_result), \
                    patch.object(Path, 'read_text', pause_prepare):
                response = pool.submit(post_result)
                try:
                    self.assertTrue(accepted.wait(5))
                    preparation = pool.submit(server.phase, dict(phase='play'), base / 'play')
                    self.assertTrue(preparing.wait(5))
                    # Resume the old result after preparation has started but
                    # before the next client exists: the original race window.
                    resume_result.set()
                    with self.assertRaises(TimeoutError):
                        response.result(timeout=0.2)
                    self.assertEqual(server.token, old_token)
                    self.assertEqual(server.launch_url, old_url)
                finally:
                    resume_result.set()
                    resume_prepare.set()
                preparation.result(timeout=5)
                next_url = response.result(timeout=5)['url']
            self.assertNotEqual(next_url, old_url)
            self.assertEqual(parse_qs(urlparse(next_url).query)['phase'], [server.token])
            with urlopen(origin + '/boxedwine-shell.js', timeout=5) as response:
                script = response.read().decode()
            self.assertIn('"phase": "play"', script)
            self.assertIn('"token": "' + server.token + '"', script)
            self.assertFalse(server.completed.is_set())
            self.assertIsNone(server.result)

    def test_post_body_from_expired_phase_cannot_complete_next_phase(self):
        with self.phase_server() as (server, base, origin):
            reading = threading.Event()
            old_init = runner.Handler.__init__

            def track_body_read(handler, *args, **kwargs):
                old_setup = handler.setup
                def setup():
                    old_setup()
                    old_read = handler.rfile.read
                    def read(size):
                        reading.set()
                        return old_read(size)
                    handler.rfile.read = read
                handler.setup = setup
                old_init(handler, *args, **kwargs)

            with patch.object(runner.Handler, '__init__', track_body_read):
                connection = HTTPConnection('127.0.0.1', server.server_port, timeout=5)
                try:
                    payload = b'{"code":111,"syncError":null}'
                    connection.putrequest('POST', '/automation/' + server.token + '/result')
                    connection.putheader('Content-Length', len(payload))
                    connection.endheaders()
                    self.assertTrue(reading.wait(5))
                    server.phase(dict(phase='play'), base / 'play')
                    connection.send(payload)
                    response = connection.getresponse()
                    self.assertEqual(response.status, 404)
                    response.read()
                finally:
                    connection.close()
            self.assertFalse(server.completed.is_set())
            self.assertIsNone(server.result)

    def test_previous_attempt_acknowledgement_cannot_navigate_into_retry(self):
        with self.phase_server() as (server, base, origin), ThreadPoolExecutor() as pool:
            waiting, resume = threading.Event(), threading.Event()
            original_wait = server.next_page.wait_for

            def delayed_wait(predicate, timeout):
                # Drop the condition lock just as a delayed handler would,
                # allowing finish and the next retry to publish before recheck.
                server.next_page.release()
                try:
                    waiting.set()
                    if not resume.wait(5):
                        raise TimeoutError('acknowledgement was not released')
                finally:
                    server.next_page.acquire()
                return original_wait(predicate, timeout)

            def post_result():
                with urlopen(Request(origin + '/automation/' + server.token + '/result',
                                     data=b'{"code":2,"syncError":null}'), timeout=10) as response:
                    return json.load(response)

            with patch.object(server.next_page, 'wait_for', side_effect=delayed_wait):
                response = pool.submit(post_result)
                try:
                    self.assertTrue(waiting.wait(5))
                    server.finish()
                    server.phase(dict(phase='install'), base / 'retry-install')
                finally:
                    resume.set()
                self.assertIsNone(response.result(timeout=5)['url'])

    @unittest.skipUnless(sys.platform == 'win32', 'Windows file sharing semantics')
    def test_profile_cleanup_waits_for_open_windows_handle(self):
        release = None
        try:
            with runner.browser_profile() as profile:
                path = Path(profile)
                handle = (path / 'chrome-cache-journal').open('wb')
                # An open Windows file denies deletion, just like a Chrome child
                # still closing its cache after taskkill returned.
                with self.assertRaises(PermissionError):
                    (path / 'chrome-cache-journal').unlink()
                # Large 3D runs can retain cache handles beyond the former
                # five-second cleanup budget even after gameplay has passed.
                release = threading.Timer(6, handle.close)
                release.start()
            self.assertFalse(path.exists())
        finally:
            if release is not None:
                release.join()

    def test_windows_profile_avoids_deep_jenkins_result_paths(self):
        with patch.object(runner.sys, 'platform', 'win32'):
            with runner.browser_profile(Path('very-long-workspace') / ('nested-' * 40)) as profile:
                self.assertEqual(Path(profile).parent.resolve(), Path(tempfile.gettempdir()).resolve())
                self.assertTrue(Path(profile).is_dir())
            self.assertFalse(Path(profile).exists())

    def test_profile_cleanup_does_not_hide_persistent_lock(self):
        profile = Mock()
        profile.cleanup.side_effect = PermissionError('profile still locked')
        with patch.object(runner.tempfile, 'TemporaryDirectory', return_value=profile), \
                patch.object(runner.sys, 'platform', 'win32'), \
                patch.object(runner.time, 'monotonic', side_effect=[0, runner.PROFILE_CLEANUP_TIMEOUT_SECONDS + 1]):
            with self.assertRaisesRegex(PermissionError, 'profile still locked'):
                with runner.browser_profile():
                    pass
        profile.cleanup.assert_called_once()

    def test_profile_cleanup_preserves_application_exception(self):
        with self.assertRaisesRegex(ValueError, 'application failure'):
            with runner.browser_profile() as profile:
                path = Path(profile)
                (path / 'cache').write_text('temporary data')
                raise ValueError('application failure')
        self.assertFalse(path.exists())

    def test_failed_http_transfers_close_instead_of_replaying_an_unknown_prefix(self):
        class ConstrainedSocket:
            def __init__(self, connection):
                self.connection = connection
                self.step = 0

            def __getattr__(self, name):
                return getattr(self.connection, name)

            def send(self, data):
                # Darwin may consume bytes and still return ENOBUFS, hiding
                # that count from callers. Retrying this send corrupts the ZIP.
                if self.step == 0 and len(data) >= 65536:
                    self.connection.sendall(data[:1234])
                    self.step = 1
                    raise OSError(errno.ENOBUFS, 'injected kernel buffer exhaustion')
                return self.connection.send(data)

            def sendall(self, data):
                # Model the original stdlib writer: its error loses the byte
                # count after a partial send, truncating the HTTP response.
                if self.step == 0 and len(data) >= 65536:
                    self.connection.sendall(data[:1234])
                    self.step = 1
                    raise OSError(errno.ENOBUFS, 'injected kernel buffer exhaustion')
                return self.connection.sendall(data)

        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            payload = bytes(range(256)) * 8192
            (base / 'filesystem.zip').write_bytes(payload)
            (base / 'app.zip').write_bytes(b'overlay')
            server = runner.AutomationServer(base, base, 'app', 0)
            self.assertEqual(server.archives['filesystem.zip'],
                             dict(size=len(payload), sha256=runner.digest(base / 'filesystem.zip')))
            get_request = server.get_request
            sockets = []
            errors = []
            server.handle_error = lambda *args: errors.append(sys.exc_info()[1])
            def accept():
                connection, address = get_request()
                wrapped = ConstrainedSocket(connection)
                sockets.append(wrapped)
                return wrapped, address
            server.get_request = accept
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                url = f'http://127.0.0.1:{server.server_port}/filesystem.zip'
                def download(_):
                    with urlopen(url, timeout=10) as response:
                        return response.read()
                def interrupted(_):
                    with self.assertRaises(IncompleteRead):
                        download(None)
                with ThreadPoolExecutor(max_workers=4) as pool:
                    list(pool.map(interrupted, range(4)))
                    server.get_request = get_request
                    self.assertEqual(list(pool.map(download, range(4))), [payload] * 4)
                self.assertEqual([s.step for s in sockets], [1] * 4)
                self.assertEqual([e.errno for e in errors], [errno.ENOBUFS] * 4)
            finally:
                server.shutdown()
                server.server_close()
                worker.join()

    def test_worker_reuses_verified_assets_and_rebuilds_changed_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            source, filesystem, cache = base / 'assets.zip', base / 'wine.zip', base / 'cache'
            with zipfile.ZipFile(source, 'w') as archive:
                archive.writestr('automation/scripts/app/Play.txt', '/files/\napp.exe\n')
                archive.writestr('automation/scripts/app/files/app.exe', b'original app')
                archive.writestr('automation/scripts/app/play/script.txt', b'DONE\r\n')
            def pin(path):
                return dict(url=path.as_uri(), size=path.stat().st_size, sha256=runner.digest(path))
            def wine(value):
                with zipfile.ZipFile(filesystem, 'w') as archive:
                    archive.writestr('home/username/.wine/user.reg', 'WINE REGISTRY Version 2\n' + value)
                return pin(filesystem)
            manifest = dict(assets=pin(source), filesystem=wine('; first root\n'), apps=['app'])
            with patch.object(runner, 'prepare', wraps=runner.prepare) as prepare:
                launches = runner.reuse_prepared(cache, manifest)
                self.assertEqual(runner.reuse_prepared(cache, manifest), launches)
                self.assertEqual(prepare.call_count, 1)
                (cache / 'app.zip').write_bytes(b'corrupt overlay')
                self.assertEqual(runner.reuse_prepared(cache, manifest), launches)
                self.assertEqual(prepare.call_count, 2)
                with zipfile.ZipFile(cache / 'app.zip') as archive:
                    self.assertEqual(archive.read('files/app.exe'), b'original app')
                manifest['filesystem'] = wine('; second root\n')
                runner.reuse_prepared(cache, manifest)
                self.assertEqual(prepare.call_count, 3)
                with zipfile.ZipFile(cache / 'app.zip') as archive:
                    self.assertIn(b'; second root', archive.read('home/username/.wine/user.reg'))

    def test_discovers_macos_chrome_outside_path(self):
        chrome = Path('/Applications/Google Chrome.app/Contents/MacOS/Google Chrome')
        with patch('wineGraphicsBrowser.sys.platform', 'darwin'), \
                patch('wineGraphicsBrowser.shutil.which', return_value=None), \
                patch.object(Path, 'is_file', lambda path: path == chrome):
            self.assertEqual(runner.find_chrome(), chrome)

    def test_native_pin_change_invalidates_browser_cache(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            (base / 'manifest.json').write_text(json.dumps(dict(filesystem_properties='filesystem.properties')))
            properties = base / 'filesystem.properties'
            properties.write_text('# shared pin\nurl=https://example.invalid/wine.zip\nsize=123\nsha256=old\n')
            manifest = runner.load_manifest(base / 'manifest.json')
            self.assertEqual(manifest['filesystem']['size'], 123)
            (base / 'prepared.json').write_text(json.dumps(dict(manifest=manifest, files={})))
            properties.write_text(properties.read_text().replace('sha256=old', 'sha256=new'))
            with self.assertRaisesRegex(ValueError, 'different manifest'):
                runner.read_prepared(base, runner.load_manifest(base / 'manifest.json'))

    def test_phases_navigate_one_browser_and_retries_start_from_install(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            build, cache, output = base / 'build', base / 'cache', base / 'results'
            build.mkdir()
            cache.mkdir()
            (cache / 'app.zip').write_bytes(b'overlay')
            (cache / 'filesystem.zip').write_bytes(b'filesystem')
            (build / 'boxedwine-shell.js').write_text('')
            client = base / 'browser.py'
            # A real HTTP client exercises the handoff, including the second
            # navigation and a failed install followed by a fresh attempt.
            client.write_text('''import json, re, sys
from urllib.request import urlopen, Request
from urllib.parse import urlsplit
url, attempt = sys.argv[1:]
origin = 'http://' + urlsplit(url).netloc
while url:
    script = urlopen(origin + '/boxedwine-shell.js').read().decode()
    config = json.loads(re.search(r'const config = (.*);', script).group(1))
    code = 2 if attempt == '1' and config['phase'] == 'install2' else 111
    payload = json.dumps(dict(code=code, syncError=None, browserErrors=[])).encode()
    response = urlopen(Request(origin + '/automation/' + config['token'] + '/result', data=payload), timeout=10)
    url = json.load(response)['url']
''')
            profiles = []
            def command(chrome, profile, url, **kwargs):
                self.assertEqual(profile.parent.resolve(), Path(tempfile.gettempdir()).resolve() if sys.platform == 'win32' else output.resolve())
                self.assertEqual(list(profile.iterdir()), [])
                (profile / 'previous-attempt-cookie').write_text('must not survive a retry')
                profiles.append(profile)
                return [sys.executable, str(client), url, str(len(profiles))]
            phases = [dict(phase=p) for p in ('install', 'install2', 'play')]
            phases[-1]['higher_renderer_memory_limit'] = True
            def browser_command(chrome, profile, url, graphics, *, higher_renderer_memory_limit):
                # The play requirement applies before either install attempt.
                self.assertTrue(higher_renderer_memory_limit)
                return command(chrome, profile, url)
            with patch.object(runner, 'automation_browser_command', side_effect=browser_command):
                result = runner.run_app(Path('unused'), build, cache, 'app', phases, output, 0, 10, 2)
            self.assertTrue(result['passed'])
            self.assertEqual(len(profiles), 2)
            self.assertNotEqual(profiles[0], profiles[1])
            self.assertTrue(all(not profile.exists() for profile in profiles))
            self.assertEqual([[p['phase'] for p in attempt] for attempt in result['attempts']],
                             [['install', 'install2'], ['install', 'install2', 'play']])

    def test_native_launch_options_and_program_arguments_stay_separate(self):
        launch = runner.parse_launch('/files/\napp.exe\n-resolution\n800x600\n-env\nWINEDLLOVERRIDES=glide2x,glide3x=\n-cpuAffinity\n1\nARGS\n-v\nwin32\n', 'app', 'Play')
        self.assertEqual(launch['args'], ['-v', 'win32'])
        self.assertEqual(launch['options'], ['-resolution', '800x600', '-env', 'WINEDLLOVERRIDES=glide2x,glide3x=', '-cpuAffinity', '1'])
        with self.assertRaises(ValueError):
            runner.parse_launch('/files/\napp.exe\n-new-option\n1', 'app', 'Play')

    def test_killed_tab_fails_promptly_and_retries_with_fresh_install(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            build, cache = base / 'build', base / 'cache'
            build.mkdir()
            cache.mkdir()
            (cache / 'app.zip').write_bytes(b'overlay')
            (cache / 'filesystem.zip').write_bytes(b'filesystem')
            (build / 'boxedwine-shell.js').write_text('')
            client = base / 'browser.py'
            client.write_text('''import json, re, sys, time
from urllib.request import urlopen, Request
from urllib.parse import urlsplit
url, attempt = sys.argv[1:]
origin = 'http://' + urlsplit(url).netloc
while url:
    script = urlopen(origin + '/boxedwine-shell.js').read().decode()
    config = json.loads(re.search(r'const config = (.*);', script).group(1))
    print('[1:1:1125/201334:WARNING:chrome/browser/ui/sad_tab.cc:257] Tab Killed: http://example.invalid/', flush=True)
    print('[1:1:1125/201334:INFO:CONSOLE:1] "example :WARNING:chrome/browser/ui/sad_tab.cc:257] Tab Killed: ' + url + '"', flush=True)
    time.sleep(0.4)
    if attempt == '1' and config['phase'] == 'install2':
        # The parent stays alive after its renderer dies. Split the diagnostic
        # across reads, as a concurrent Chromium log writer can do.
        print('[1:1:1125/201334:WARNING:chrome/browser/ui/sad_tab.cc:257] Tab Kil', end='', flush=True)
        time.sleep(0.4)
        print('led: ' + url, flush=True)
        time.sleep(30)
        raise SystemExit(9)
    payload = json.dumps(dict(code=111, syncError=None, browserErrors=[])).encode()
    response = urlopen(Request(origin + '/automation/' + config['token'] + '/result', data=payload), timeout=10)
    url = json.load(response)['url']
''')
            profiles = []
            def command(chrome, profile, url, graphics, **kwargs):
                profiles.append(profile)
                return [sys.executable, str(client), url, str(len(profiles))]
            start = time.monotonic()
            with patch.object(runner, 'automation_browser_command', side_effect=command):
                result = runner.run_app(Path('unused'), build, cache, 'app',
                                        [dict(phase=p) for p in ('install', 'install2', 'play')],
                                        base / 'results', 0, 20, 2)
            self.assertLess(time.monotonic() - start, 10)
            self.assertTrue(result['passed'])
            self.assertEqual(len(profiles), 2)
            self.assertNotEqual(profiles[0], profiles[1])
            self.assertEqual([[p['phase'] for p in attempt] for attempt in result['attempts']],
                             [['install', 'install2'], ['install', 'install2', 'play']])
            failure = result['attempts'][0][-1]
            self.assertEqual(failure['reason'], 'renderer_terminated')
            self.assertIn('Chromium automation tab killed:', failure['browserErrors'][0])
            self.assertFalse(failure['passed'])

    def test_preparation_preserves_recordings_and_binary_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            cache = Path(directory)
            recording = b'VERSION=2\r\nSCREENSHOT=1,2,3,4,final-dialog-body.bmp\r\nWHILEWAITING=5,LBUTTON,630,14,550,448\r\nDONE\r\n'
            with zipfile.ZipFile(cache / 'automation-assets.zip', 'w') as archive:
                archive.writestr('automation/scripts/app/files/app.exe', b'original executable\0\xff')
                for phase in runner.PHASES:
                    archive.writestr(f'automation/scripts/app/{phase}.txt', '/files/\napp.exe\n-resolution\n1024x768')
                    archive.writestr(f'automation/scripts/app/{phase.lower()}/script.txt', recording)
                    archive.writestr(f'automation/scripts/app/{phase.lower()}/screenshot1.bmp', b'original bitmap')
                    archive.writestr(f'automation/scripts/app/{phase.lower()}/final-dialog-body.bmp', b'packaged cropped bitmap')
            with zipfile.ZipFile(cache / 'filesystem.zip', 'w') as archive:
                archive.writestr('home/username/.wine/user.reg', 'WINE REGISTRY Version 2\n')
            with patch.object(runner, 'download'):
                launches = runner.prepare(cache, dict(assets={}, filesystem={}, apps=['app']))
            self.assertEqual([item['phase'] for item in launches['app']], ['install', 'install2', 'play'])
            with zipfile.ZipFile(cache / 'app.zip') as overlay:
                self.assertEqual(overlay.read('files/app.exe'), b'original executable\0\xff')
                for phase in ('install', 'install2', 'play'):
                    self.assertEqual(overlay.read(f'automation/{phase}/script.txt'), recording)
                    self.assertEqual(overlay.read(f'automation/{phase}/screenshot1.bmp'), b'original bitmap')
                    self.assertEqual(overlay.read(f'automation/{phase}/final-dialog-body.bmp'), b'packaged cropped bitmap')

    def test_registry_changes_only_native_automation_settings(self):
        original = b'WINE REGISTRY Version 2\n\n[Software\\\\Wine\\\\Direct3D] 123\n"renderer"="gl"\n"unrelated"="keep"\n\n[Software\\\\Other]\n"renderer"="keep"\n'
        updated = runner.automation_registry(original)
        self.assertIn(b'"renderer"="gdi"', updated)
        self.assertIn(b'"DirectDrawRenderer"="gdi"', updated)
        self.assertIn(b'"unrelated"="keep"', updated)
        self.assertIn(b'[Software\\\\Other]\n"renderer"="keep"', updated)
        self.assertNotIn(b'"renderer"="gl"', updated)
        self.assertEqual(updated, runner.automation_registry(updated))

    def test_download_rejects_corruption(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'cached.zip'
            source = Path(directory) / 'source.zip'
            source.write_bytes(b'bad archive')
            pin = dict(url=source.as_uri(), size=source.stat().st_size, sha256='0' * 64)
            with patch.object(runner.time, 'sleep'), self.assertRaisesRegex(ValueError, 'mismatch'):
                runner.download(pin, path)
            self.assertFalse(path.exists())

    def test_junit_reports_failed_app_and_passed_retry(self):
        results = [dict(target='mt', app='first', passed=False, attempts=[[dict(code=0)]]),
                   dict(target='jit', app='second', passed=True, attempts=[[dict(code=2)], [dict(code=111)]])]
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            runner.write_results(output, results)
            suite = runner.ET.parse(output / 'junit.xml').getroot()
            self.assertEqual(suite.attrib['tests'], '2')
            self.assertEqual(suite.attrib['failures'], '1')
            self.assertEqual(suite.find('testcase/failure').attrib['message'], 'Browser automation failed')
            self.assertEqual(json.loads((output / 'results.json').read_text()), results)


if __name__ == '__main__':
    unittest.main()
