import hashlib
import json
import io
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from urllib.parse import parse_qs, urljoin, urlsplit
from unittest import mock

import build_site


def create_zip(path, files=None):
    with zipfile.ZipFile(path, "w") as archive:
        for name, content in (files or {}).items():
            archive.writestr(name, content)


class PullRequestRetentionTests(unittest.TestCase):
    def test_open_pull_requests_are_paginated(self):
        pages = [[{'number': i} for i in range(1, 101)], [{'number': 187}]]
        responses = [io.BytesIO(json.dumps(page).encode()) for page in pages]
        with mock.patch.object(build_site.urllib.request, 'urlopen', side_effect=responses) as request:
            slugs = build_site.get_open_pr_slugs()
        self.assertEqual(101, len(slugs))
        self.assertIn('PR-187', slugs)
        self.assertIn('page=2', request.call_args.args[0].full_url)

    def test_closed_and_merged_prs_are_removed_from_builds_and_demos(self):
        with tempfile.TemporaryDirectory() as temporary:
            site = Path(temporary)
            for kind in ('branches', 'demos/build'):
                for slug in ('master', 'PR-187', 'PR-186', 'PR-185', 'old-branch'):
                    (site / kind / slug / '1').mkdir(parents=True)
            with mock.patch.object(build_site, 'get_remote_branch_slugs', return_value={'master'}), \
                    mock.patch.object(build_site, 'get_open_pr_slugs', return_value={'PR-187'}):
                build_site.prune_removed_demo_branches(site)
            for kind in ('branches', 'demos/build'):
                for slug in ('master', 'PR-187'):
                    self.assertTrue((site / kind / slug).is_dir())
                for slug in ('PR-186', 'PR-185', 'old-branch'):
                    self.assertFalse((site / kind / slug).exists())

    def test_api_failure_preserves_prs_but_still_prunes_stale_branches(self):
        with tempfile.TemporaryDirectory() as temporary:
            site = Path(temporary)
            for slug in ('master', 'old-branch', 'PR-187'):
                (site / 'branches' / slug).mkdir(parents=True)
            with mock.patch.object(build_site, 'get_remote_branch_slugs', return_value={'master'}), \
                    mock.patch.object(build_site.urllib.request, 'urlopen', side_effect=OSError('unavailable')):
                build_site.prune_removed_demo_branches(site)
            self.assertTrue((site / 'branches/PR-187').exists())
            self.assertFalse((site / 'branches/old-branch').exists())

    def test_prune_only_rebuilds_index_without_inventing_a_build(self):
        with tempfile.TemporaryDirectory() as temporary:
            site = Path(temporary)
            for slug in ('PR-187', 'PR-186'):
                branch = site / 'branches' / slug
                (branch / 'builds/1').mkdir(parents=True)
                (branch / 'branch.json').write_text(json.dumps({'name': slug}))
                (branch / 'builds/1/build.json').write_text('{"buildNumber": 1}')
                (site / 'demos/build' / slug / '1').mkdir(parents=True)
            with mock.patch('sys.argv', ['build_site.py', '--site-dir', str(site), '--prune-only']), \
                    mock.patch.object(build_site, 'get_remote_branch_slugs', return_value={'master'}), \
                    mock.patch.object(build_site, 'get_open_pr_slugs', return_value={'PR-187'}):
                build_site.main()
            branches = json.loads((site / 'builds.json').read_text())['branches']
            self.assertEqual(['PR-187'], [branch['name'] for branch in branches])
            self.assertFalse((site / 'demos/build/PR-186').exists())
            self.assertTrue((site / 'demos/build/PR-187').exists())

    def test_pr_demos_do_not_replace_the_shared_default(self):
        with tempfile.TemporaryDirectory() as temporary:
            site = Path(temporary)
            index = site / 'demos/index.html'
            index.parent.mkdir()
            index.write_text('shared demos')
            build_site.render_demos_html(site, 'PR-187', 'PR-187', 1, [], [])
            self.assertEqual('shared demos', index.read_text())

    def test_legacy_pr_default_is_restored_to_latest_non_pr_demo(self):
        with tempfile.TemporaryDirectory() as temporary:
            site = Path(temporary)
            index = site / 'demos/index.html'
            index.parent.mkdir()
            index.write_text('<a href="build/PR-187/1/mt/boxedwine.html">demo</a>')
            for slug, date in (('master', '2026-01-01'), ('feature', '2026-02-01'), ('PR-187', '2026-03-01')):
                branch = site / 'branches' / slug
                (branch / 'builds/1').mkdir(parents=True)
                (branch / 'branch.json').write_text(json.dumps({'name': slug}))
                (branch / 'builds/1/build.json').write_text(json.dumps(
                    {'buildNumber': 1, 'result': 'SUCCESS', 'builtAt': date}))
                (site / 'demos/build' / slug / '1').mkdir(parents=True)
            build_site.repair_pr_default_demos(site)
            self.assertIn('build/feature/1/', index.read_text())
            self.assertNotIn('build/PR-187/', index.read_text())


class BuildFailureTests(unittest.TestCase):
    def fixture_build(self, result, log=True):
        return {"branchSlug": "test", "buildNumber": 3, "result": result,
                "artifacts": [{"name": "build-3.zip", "path": "artifacts/build-3.zip", "size": 12}],
                "log": {"path": "console.log", "size": 40} if log else None}

    def test_failure_rendering_hides_old_artifacts_and_never_falls_back_to_demos(self):
        for result in ("FAILURE", "UNSTABLE", "ABORTED", "NOT_BUILT", "failure"):
            for log in (True, False):
                with self.subTest(result=result, log=log):
                    page = build_site.render_builds([self.fixture_build(result, log)])
                    self.assertNotIn("build-3.zip", page)
                    self.assertNotIn("Demos</a>", page)
                    self.assertIn("Error Log" if log else "Log unavailable", page)

    def test_success_rendering_keeps_download_and_demo_links(self):
        page = build_site.render_builds([self.fixture_build("SUCCESS")])
        self.assertIn("build-3.zip", page)
        self.assertIn("Demos</a>", page)
        self.assertNotIn("Error Log", page)

    @unittest.skipUnless(shutil.which("node"), "requires Node.js for generated JavaScript")
    def test_generated_javascript_renders_failure_links(self):
        with tempfile.TemporaryDirectory() as directory:
            site = Path(directory)
            build_site.render_html(site, [], "Builds", "")
            scripts = re.findall(r"<script>(.*?)</script>", (site / "index.html").read_text(), re.S)
            cases = [self.fixture_build(result, log) for result in
                     ("FAILURE", "UNSTABLE", "ABORTED", "NOT_BUILT", "failure", "SUCCESS")
                     for log in (True, False)]
            script = "const document = {getElementById: () => ({addEventListener() {}})};\n"
            script += scripts[-1]
            script += "\nconsole.log(JSON.stringify(" + json.dumps(cases) + ".map(renderArtifacts)));"
            completed = subprocess.run(["node", "-e", script], text=True, capture_output=True, check=True)
            for build, rendered in zip(cases, json.loads(completed.stdout)):
                with self.subTest(build=build):
                    if build["result"] == "SUCCESS":
                        self.assertIn("build-3.zip", rendered)
                        self.assertIn("Demos</a>", rendered)
                    else:
                        self.assertNotIn("build-3.zip", rendered)
                        self.assertNotIn("Demos</a>", rendered)
                        self.assertIn("Error Log" if build["log"] else "Log unavailable", rendered)

    def test_failure_cli_preserves_previous_demos_and_publishes_log_without_build_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            site = base / "site"
            previous_demo = site / "demos/index.html"
            previous_demo.parent.mkdir(parents=True)
            previous_demo.write_text("previous successful demos")
            log = base / "console.log"
            log.write_text("early compiler error <file> & details\n")
            artifact = base / "stale.zip"
            artifact.write_bytes(b"previous build")
            with (
                mock.patch("sys.argv", ["build_site.py", "--site-dir", str(site),
                    "--branch", "test", "--build-number", "3", "--result", "FAILURE",
                    "--artifact", str(artifact), "--log", str(log),
                    "--demo-source", str(base / "missing-demos"),
                    "--single-threaded-dir", str(base / "missing-runner"),
                    "--skip-prune-removed-demo-branches"]),
                mock.patch.object(build_site, "validate_demo_root_zips") as validate,
                mock.patch.object(build_site, "update_demos") as update,
            ):
                build_site.main()
            validate.assert_not_called()
            update.assert_not_called()
            metadata = json.loads((site / "branches/test/builds/3/build.json").read_text())
            self.assertEqual([], metadata["artifacts"])
            self.assertEqual(log.read_bytes(), (site / metadata["log"]["path"]).read_bytes())
            self.assertEqual("previous successful demos", previous_demo.read_text())
            self.assertFalse((site / "branches/test/builds/3/artifacts").exists())
            self.assertEqual(3, json.loads((site / "builds.json").read_text())["branches"][0]["builds"][0]["buildNumber"])


class DemoRootSelectionTests(unittest.TestCase):
    def test_manifest_lists_only_current_demo_while_retired_archive_remains(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            retired = source / 'SystemShock2Demo.zip'
            retired.write_bytes(b'retired archive must not be opened')
            current = 'SystemShock2Demo-r2.zip'
            create_zip(source / current, {'shock2.exe': b'original game', 'current/': b''})
            entry = {'exe': 'shock2.exe', 'title': 'System Shock 2 Demo'}
            for manifest in ({'demos': {current: entry}}, {current: entry},
                             {'demos': [{'zip': current, **entry}]}, [{'zip': current, **entry}]):
                with self.subTest(manifest=manifest):
                    (source / 'demos.json').write_text(json.dumps(manifest))
                    demos = build_site.discover_demos(source)
                    self.assertEqual([current], [demo['zip'] for demo in demos])
                    self.assertEqual('shock2.exe', demos[0]['program'])
                    self.assertEqual(b'retired archive must not be opened', retired.read_bytes())

    def test_empty_manifest_selects_nothing_but_absent_manifest_discovers_archives(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            create_zip(source / 'game.zip', {'game.exe': b'original game'})
            self.assertEqual(['game.zip'], [demo['zip'] for demo in build_site.discover_demos(source)])
            (source / 'demos.json').write_text('{"demos": {}}')
            self.assertEqual([], build_site.discover_demos(source))

    def test_web_filesystem_migrates_full_and_old_gdi_roots_and_defaults_other_demos(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            demo_source = Path(temp_dir)
            for name in ("TinyCore15Wine11.0-web.zip", "TinyCore15Wine11.0.zip",
                         "boxedwine.3.zip", "boxedwine.gdi.3.zip"):
                create_zip(demo_source / name)
            for name in ("gdi.zip", "normal.zip", "explicit.zip", "full.zip"):
                create_zip(demo_source / name, {"game.exe": b""})
            (demo_source / "demos.json").write_text(json.dumps({"demos": {
                "gdi.zip": {"exe": "game.exe", "root": "boxedwine.gdi.3.zip"},
                "normal.zip": {"exe": "game.exe", "root": "boxedwine.3.zip"},
                "explicit.zip": {"exe": "game.exe", "directDrawRenderer": "gdi"},
                "full.zip": {"exe": "game.exe", "root": "TinyCore15Wine11.0.zip"},
            }}))
            demos = {demo["zip"]: demo for demo in build_site.discover_demos(demo_source)}

        self.assertEqual({"gdi.zip", "normal.zip", "explicit.zip", "full.zip"}, set(demos))
        for name, expected in (("gdi.zip", "gdi"), ("normal.zip", None),
                               ("explicit.zip", "gdi"), ("full.zip", None)):
            demo = demos[name]
            self.assertEqual("TinyCore15Wine11.0-web.zip", demo["root"])
            self.assertEqual(expected, demo["directDrawRenderer"])
            for url in (
                build_site.build_demo_launch_url("st", demo),
                build_site.demo_launch_url("branch", "1", "mt-jit", demo),
            ):
                query = parse_qs(urlsplit(url).query)
                if expected is None:
                    self.assertEqual(["game.exe"], query["p"])
                    self.assertNotIn("args", query)
                else:
                    self.assertEqual(["cmd"], query["p"])
                    self.assertIn(f'/v DirectDrawRenderer /t REG_SZ /d {expected} /f && "game.exe"', query["args"][0])

    def test_per_demo_root_is_used_and_root_zips_are_not_demos(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            site_dir = temp / "site"
            demo_source = temp / "demo-source"
            runner_source = temp / "runner"
            demo_source.mkdir()
            runner_source.mkdir()

            create_zip(demo_source / "boxedwine.3.zip")
            create_zip(demo_source / "boxedwine.gdi.3.zip")
            create_zip(demo_source / "boxedwine.2.zip")
            create_zip(demo_source / "boxedwine.gdi.2.zip")
            create_zip(demo_source / "ddraw.zip", {"ddraw.exe": b""})
            create_zip(demo_source / "d3d.zip", {"d3d.exe": b""})
            (demo_source / "Lesson Disc.iso").write_bytes(b"original disc fixture")
            (demo_source / "demos.json").write_text(
                json.dumps(
                    {
                        "demos": {
                            "ddraw.zip": {
                                "exe": "ddraw.exe",
                                "root": "boxedwine.gdi.3.zip",
                                "urlParams": {"cdrom": "e:Lesson Disc.iso", "cdromBase": "../../../../apps/"},
                            },
                            "d3d.zip": {"exe": "d3d.exe"},
                        }
                    }
                ),
                encoding="utf-8",
            )
            (runner_source / "boxedwine.html").write_text("", encoding="utf-8")

            build_site.update_demos(
                site_dir,
                "test/branch",
                "test__branch",
                "1",
                demo_source,
                [{"mode": "st", "label": "Single Threaded", "source": runner_source}],
                5,
            )

            build_dir = site_dir / "demos" / "build" / "test__branch" / "1"
            page = (build_dir / "index.html").read_text(encoding="utf-8")
            self.assertEqual(2, page.count('class="demo-card"'))
            self.assertIn("root=boxedwine.gdi.3.zip&amp;app=ddraw.zip", page)
            self.assertIn("root=boxedwine.3.zip&amp;app=d3d.zip", page)
            self.assertTrue((build_dir / "st" / "boxedwine.3.zip").exists())
            self.assertTrue((build_dir / "st" / "boxedwine.gdi.3.zip").exists())
            self.assertEqual((site_dir / "demos/apps/Lesson Disc.iso").read_bytes(), b"original disc fixture")
            self.assertEqual(list(build_dir.rglob("*.iso")), [])
            self.assertIn("cdrom=e:Lesson%20Disc.iso&amp;cdromBase=../../../../apps/", page)
            self.assertNotIn("Boxedwine.2", page)
            self.assertNotIn("Boxedwine.Gdi.2", page)

    def test_legacy_boxedwine_zip_remains_the_default_fallback(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            site_dir = temp / "site"
            demo_source = temp / "demo-source"
            runner_source = temp / "runner"
            demo_source.mkdir()
            runner_source.mkdir()

            create_zip(demo_source / "boxedwine.zip")
            create_zip(demo_source / "game.zip", {"game.exe": b""})
            (runner_source / "boxedwine.html").write_text("", encoding="utf-8")

            build_site.update_demos(
                site_dir,
                "legacy",
                "legacy",
                "1",
                demo_source,
                [{"mode": "st", "label": "Single Threaded", "source": runner_source}],
                5,
            )

            page = (
                site_dir / "demos" / "build" / "legacy" / "1" / "index.html"
            ).read_text(encoding="utf-8")
            self.assertIn("root=boxedwine.zip&amp;app=game.zip", page)


class DemoRootValidationTests(unittest.TestCase):
    def test_referenced_roots_use_exact_declared_profiles(self):
        config = {
            "profiles": {
                "normal-v3": {"filename": "boxedwine.3.zip"},
                "gdi-v3": {"filename": "boxedwine.gdi.3.zip"},
            }
        }
        with tempfile.TemporaryDirectory() as temp_dir:
            demo_source = Path(temp_dir)
            create_zip(demo_source / "boxedwine.3.zip")
            create_zip(demo_source / "boxedwine.gdi.3.zip")
            demos = [
                {"root": "boxedwine.3.zip"},
                {"root": "boxedwine.gdi.3.zip"},
            ]
            with (
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "load_config",
                    return_value=config,
                ),
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "verify_patch_series",
                ) as verify_patches,
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "validate_archive",
                    side_effect=lambda path, _config, profile: {
                        "profile": profile,
                        "archive": {"filename": path.name},
                    },
                ) as validate_archive,
            ):
                reports = build_site.validate_demo_root_zips(
                    demo_source,
                    demos,
                    "roots.json",
                )

        verify_patches.assert_called_once_with(config)
        self.assertEqual(
            ["boxedwine.3.zip", "boxedwine.gdi.3.zip"],
            list(reports),
        )
        self.assertEqual(
            ["normal-v3", "gdi-v3"],
            [call.args[2] for call in validate_archive.call_args_list],
        )

    def test_missing_referenced_root_is_rejected(self):
        config = {
            "profiles": {
                "normal-v3": {"filename": "boxedwine.3.zip"},
            }
        }
        with tempfile.TemporaryDirectory() as temp_dir:
            with (
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "load_config",
                    return_value=config,
                ),
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "verify_patch_series",
                ),
                self.assertRaisesRegex(FileNotFoundError, "Demo root ZIP not found"),
            ):
                build_site.validate_demo_root_zips(
                    Path(temp_dir),
                    [{"root": "boxedwine.3.zip"}],
                    "roots.json",
                )

    def test_undeclared_referenced_root_is_rejected(self):
        config = {"profiles": {}}
        with tempfile.TemporaryDirectory() as temp_dir:
            demo_source = Path(temp_dir)
            create_zip(demo_source / "custom.zip")
            with (
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "load_config",
                    return_value=config,
                ),
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "verify_patch_series",
                ),
                self.assertRaisesRegex(
                    build_site.webgl_filesystem.ValidationError,
                    "not declared",
                ),
            ):
                build_site.validate_demo_root_zips(
                    demo_source,
                    [{"root": "custom.zip"}],
                    "roots.json",
                )

    def test_cli_validation_failure_does_not_create_site_outputs(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            temp = Path(temp_dir)
            site_dir = temp / "site"
            demo_source = temp / "demos"
            runner_source = temp / "runner"
            demo_source.mkdir()
            runner_source.mkdir()
            create_zip(demo_source / "boxedwine.3.zip")
            create_zip(demo_source / "game.zip", {"game.exe": b""})
            with (
                mock.patch.object(
                    build_site.webgl_filesystem,
                    "load_config",
                    side_effect=build_site.webgl_filesystem.ValidationError("stale root"),
                ),
                mock.patch(
                    "sys.argv",
                    [
                        "build_site.py",
                        "--site-dir",
                        str(site_dir),
                        "--demo-source",
                        str(demo_source),
                        "--single-threaded-dir",
                        str(runner_source),
                    ],
                ),
                self.assertRaisesRegex(SystemExit, "1"),
            ):
                build_site.main()

            self.assertFalse(site_dir.exists())


class DemoWindowsVersionTests(unittest.TestCase):
    def test_renderer_and_windows_version_share_one_launcher_and_preserve_args(self):
        demo = {
            "zip": "game.zip", "program": "Game Folder/game.exe",
            "windowsVersion": "win98", "directDrawRenderer": "gdi",
            "urlParams": [("args", "-setup"), ("bpp", "16")],
        }
        query = parse_qs(urlsplit(build_site.demo_launch_url("branch", "1", "mt", demo)).query)
        self.assertEqual(["cmd"], query["p"])
        self.assertEqual(["16"], query["bpp"])
        self.assertEqual(1, len(query["args"]))
        self.assertEqual(
            '/c reg add "HKCU\\Software\\Wine\\Direct3D" '
            '/v DirectDrawRenderer /t REG_SZ /d gdi /f && '
            'reg add "HKCU\\Software\\Wine\\AppDefaults\\game.exe" '
            '/v Version /t REG_SZ /d win98 /f && "Game Folder/game.exe" -setup',
            query["args"][0],
        )

    def test_renderer_can_wrap_an_existing_batch_file(self):
        program, params = build_site.apply_demo_settings("c:/c3.bat", [], direct_draw_renderer="gdi")
        self.assertEqual("cmd", program)
        self.assertTrue(dict(params)["args"].endswith('&& "c:/c3.bat"'))

    def test_invalid_renderer_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Invalid DirectDraw renderer"):
            build_site.apply_demo_settings("game.exe", [], direct_draw_renderer="invalid")

    def test_windows_version_wraps_only_the_selected_demo(self):
        tomb_demo = {
            "zip": "TombRaider3.zip",
            "program": "tomb3.exe",
            "windowsVersion": "win98",
            "urlParams": [],
        }
        url = build_site.build_demo_launch_url("st", tomb_demo)

        self.assertIn("p=cmd", url)
        self.assertIn(
            "reg%20add%20%22HKCU%5CSoftware%5CWine%5CAppDefaults%5Ctomb3.exe%22",
            url,
        )
        self.assertIn("/d%20win98%20/f%20%26%26%20%22tomb3.exe%22", url)

    def test_windows_version_preserves_program_arguments(self):
        demo = {
            "zip": "game.zip",
            "program": "Game Folder/game.exe",
            "windowsVersion": "win95",
            "urlParams": [("args", "-setup"), ("bpp", "16")],
        }
        url = build_site.build_demo_launch_url("st", demo)

        self.assertIn("AppDefaults%5Cgame.exe", url)
        self.assertIn("%22Game%20Folder/game.exe%22%20-setup", url)
        self.assertIn("&bpp=16&", url)

    def test_invalid_windows_version_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Invalid Wine Windows version"):
            build_site.build_demo_launch_url(
                "st",
                {
                    "zip": "game.zip",
                    "program": "game.exe",
                    "windowsVersion": "not-windows",
                    "urlParams": [],
                },
            )


class PublishedAssetUrlTests(unittest.TestCase):
    def test_halo_launch_and_gallery_order(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            shutil.copyfile(Path(__file__).with_name("demos.example.json"), source / "demos.json")
            create_zip(source / "halo.zip", {"halo.exe": b""})
            for name in ("web-halflife-v56-r3.zip", "javasolitaire.zip", "mw3.zip",
                         "mechcommander2-demo-overlay.zip"):
                create_zip(source / name, {"game.exe": b""})
            demos = build_site.discover_demos(source)
            runners = [{"mode": mode, "label": label} for mode, label, _ in build_site.DEMO_RUNNER_SPECS]
            cards = build_site.render_demo_cards(
                demos, lambda demo, mode: build_site.build_demo_launch_url(mode, demo), runners)
            self.assertEqual(re.findall(r"<h2>(.*?)</h2>", cards),
                             ["Half-Life: Uplink", "Halo", "Java Solitaire",
                              "MechCommander 2", "MechWarrior 3"])
            halo, = [demo for demo in demos if demo["zip"] == "halo.zip"]
            self.assertEqual(cards.count("app=halo.zip"), len(runners))
            for mode, *_ in build_site.DEMO_RUNNER_SPECS:
                for link in (build_site.demo_launch_url("branch", "1", mode, halo),
                             build_site.build_demo_launch_url(mode, halo)):
                    query = parse_qs(urlsplit(link).query)
                    self.assertEqual([build_site.DEFAULT_DEMO_ROOT_ZIP], query["root"])
                    self.assertEqual(["true"], query["auto"])
                    self.assertEqual(["halo.zip"], query["app"])
                    self.assertEqual(["halo.exe"], query["p"])
                    self.assertEqual(["-novideo -vidmode 640,480,60"], query["args"])
                    self.assertEqual(["640x480"], query["resolution"])
                    self.assertEqual(["gl"], query["registry"])
                    self.assertEqual(["nomono"], query["wine-override"])

    def example_demo_queries(self, game, *, archive=None, launcher=None):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory)
            shutil.copyfile(Path(__file__).with_name("demos.example.json"), source / "demos.json")
            archive = archive or f"web-{game}-v56-r2.zip"
            launcher = launcher or f"web-{game}.bat"
            create_zip(source / archive, {f"home/username/.wine/drive_c/{launcher}": b""})
            demo, = build_site.discover_demos(source)
            for mode, *_ in build_site.DEMO_RUNNER_SPECS:
                links = (build_site.demo_launch_url("branch", "1", mode, demo),
                         build_site.build_demo_launch_url(mode, demo))
                for link in links:
                    yield parse_qs(urlsplit(link).query)

    def test_player_controller_prompt_requires_verified_support(self):
        defaults = build_site.demo_manifest_entries(
            json.loads(Path(__file__).with_name('demos.example.json').read_text(encoding='utf-8')))

        def presentation(name, **entry):
            fields = build_site.demo_display_fields(name, entry, defaults)
            return build_site.demo_presentation(dict(title=name, **fields))

        def supports(name, **entry):
            return presentation(name, **entry)['supportsController']

        self.assertTrue(supports('web-f16-v56-r2.zip'))
        self.assertTrue(supports('web-descent3-v56-r3.zip'))
        self.assertTrue(supports('halo.zip'))
        setup = presentation('halo.zip')['controllerSetup']
        self.assertIn('Settings → Gamepads', setup)
        self.assertIn('Available Devices', setup)
        self.assertIn('Settings → Controls Setup', setup)
        racing = presentation('web-nfshp2-v56-r3.zip')
        self.assertTrue(racing['supportsController'])
        self.assertIn('Options → Controller Options', racing['controllerSetup'])
        nitemare = presentation('web-nitemare-v56-r2.zip')
        self.assertTrue(nitemare['supportsController'])
        self.assertIn('Configure Game → Hardware', nitemare['controllerSetup'])
        self.assertIn('Joystick', nitemare['controllerSetup'])
        self.assertFalse(supports('web-f16-v56-r2.zip', supportsController=False))
        self.assertFalse(supports('web-spherejongg-v56-r2.zip'))
        self.assertFalse(supports('unknown.zip', type='Games'))
        self.assertTrue(supports('other.zip', type='Games', supportsController=True))

    def test_joystick_filter_marks_only_supported_games_on_both_indexes(self):
        demos = [
            dict(title=name, stem=name, zip=name + '.zip', program=name + '.exe',
                 type=category, supportsController=supported)
            for name, category, supported in [
                ('flight', 'Games', True), ('puzzle', 'Games', False),
                ('editor', 'Apps', True), ('benchmark', 'Benchmarks', True),
            ]
        ]
        with tempfile.TemporaryDirectory() as directory:
            site = Path(directory)
            build = site / 'demos' / 'build' / 'branch' / '1'
            build.mkdir(parents=True)
            build_site.render_demos_html(site, 'branch', 'branch', 1, demos, [])
            build_site.render_build_demo_html(build, 'branch', 1, demos, [])
            for folder in (site / 'demos', build):
                page = (folder / 'index.html').read_text(encoding='utf-8')
                self.assertIn('data-type="Joystick"', page)
                cards = re.findall(r'<article class="demo-card" (.*?)</article>', page, re.S)
                self.assertEqual(len(cards), 4)
                eligible = [card for card in cards if 'data-controller' in card]
                self.assertEqual(len(eligible), 1)
                self.assertIn('data-category="Games"', eligible[0])
                self.assertIn('<h2>flight</h2>', eligible[0])

    def test_f16_web_demo_keeps_direct3d_available_for_glide(self):
        for query in self.example_demo_queries("f16"):
            self.assertEqual(["gl"], query["registry"])
            self.assertNotIn("glide", " ".join(query.get("env", [])).lower())

    def test_f16_web_demo_enables_audio_before_launch(self):
        for query in self.example_demo_queries("f16"):
            self.assertEqual(["cmd"], query["p"])
            self.assertEqual(
                [r'/c reg add "HKCU\Software\Wine\Drivers" /v Audio /t REG_SZ /d oss /f && c:\web-f16.bat'],
                query["args"],
            )
            self.assertEqual(["22050"], query["audioFreq"])

    def test_f22_web_demo_uses_22050_hz_for_radio_voices(self):
        for query in self.example_demo_queries("f22"):
            self.assertEqual(["22050"], query.get("audioFreq"))

    def test_motorhead_web_demo_matches_directsound_primary_buffer_rate(self):
        for query in self.example_demo_queries("motorhead"):
            self.assertEqual(["22050"], query.get("audioFreq"))

    def test_tropico_desktop_covers_the_tutorial_mouse_range(self):
        for query in self.example_demo_queries("tropico", archive="tropico-demo-overlay.zip",
                                               launcher="tropico-demo.bat"):
            self.assertEqual(["c:/tropico-demo.bat"], query.get("p"))
            self.assertEqual(["1024x768"], query.get("resolution"))

    def test_published_links_resolve_assets_in_all_modes_and_page_locations(self):
        with tempfile.TemporaryDirectory() as directory:
            state = Path(directory) / 'state.json'
            state.write_text(json.dumps({'schemaVersion': 1,
                'demoManifest': {'game.zip': {'exe': 'game.exe', 'urlParams': {'extract': '1'}}},
                'archives': [{'zip': 'game.zip', 'program': 'game.exe', 'zipParam': 'app'}]}))
            for public_url in ('https://boxedwine.org/builds/',
                               'https://BOXEDWINE.org:443/preview/builds/',
                               'https://fixture.invalid/builds/'):
                demos, _, root_url = build_site.published_demo_inputs(
                    state, build_site.DEFAULT_DEMO_ROOT_CONFIG, public_url, [])
                root_base = root_url.rsplit('/', 1)[0] + '/'
                for archive in ('app', 'overlay'):
                    demo = {**demos[0], 'zipParam': archive,
                            'buildIdentities': {mode: 'bwgl-' + mode for mode, *_ in build_site.DEMO_RUNNER_SPECS}}
                    for mode, *_ in build_site.DEMO_RUNNER_SPECS:
                        urls = [(public_url + 'demos/index.html',
                                 build_site.demo_launch_url('master', '143', mode, demo)),
                                (public_url + 'demos/build/master/143/index.html',
                                 build_site.build_demo_launch_url(mode, demo))]
                        for page, link in urls:
                            with self.subTest(public_url=public_url, archive=archive, mode=mode, page=page):
                                launcher = urljoin(page, link)
                                query = parse_qs(urlsplit(launcher).query)
                                expected_root_base = root_base if 'fixture.invalid' in public_url else urlsplit(root_base).path
                                self.assertEqual([expected_root_base], query['rootBase'])
                                self.assertEqual([urlsplit(public_url).path + 'demos/apps/'], query[archive + 'Base'])
                                unused = 'overlayBase' if archive == 'app' else 'appBase'
                                self.assertNotIn(unused, query)
                                self.assertEqual(urlsplit(root_url).path,
                                                 urlsplit(urljoin(launcher, query['rootBase'][0] + query['root'][0])).path)
                                self.assertEqual(public_url + 'demos/apps/game.zip',
                                                 urljoin(launcher, query[archive + 'Base'][0] + query[archive][0]))
                                self.assertEqual(['1'], query['extract'])
                                self.assertEqual(['bwgl-' + mode], query['buildid'])

    def test_mixed_app_and_overlay_keep_both_bases_and_replace_stale_values(self):
        params = [('root', 'root.zip'), ('app', 'game.zip'), ('overlay', 'patch.zip'),
                  ('appBase', 'old-app/'), ('overlayBase', 'old-overlay/'), ('rootBase', 'old-root/')]
        result = build_site.published_asset_params(params, {
            'rootBase': '/v2/41/', 'archiveBase': '/builds/demos/apps/'})
        self.assertEqual(params[:3] + [('rootBase', '/v2/41/'),
            ('appBase', '/builds/demos/apps/'), ('overlayBase', '/builds/demos/apps/')], result)

    def test_different_scheme_or_port_keeps_absolute_asset_url(self):
        for url in ('http://boxedwine.org/v2/41/', 'https://boxedwine.org:8443/v2/41/'):
            self.assertEqual(url, build_site.site_relative_asset_url(url, 'https://boxedwine.org/builds/'))


class DemoBuildIdentityTests(unittest.TestCase):
    def test_all_mode_links_resolve_to_copied_runtime_and_root_identities(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            source = base / 'source'
            source.mkdir()
            root = source / 'TinyCore15Wine11.0-web.zip'
            create_zip(root, {build_site.webgl_build_identity.WINE_DLL: b'fixture DLL'})
            create_zip(source / 'game.zip', {'game.exe': b'fixture game'})
            runners = []
            for mode in ('st', 'mt', 'st-jit', 'mt-jit'):
                runtime = base / mode
                runtime.mkdir()
                for name in build_site.webgl_build_identity.RUNTIME_FILES:
                    (runtime / name).write_text(mode + '-' + name)
                (runtime / 'boxedwine.html').write_text(
                    '<head></head><body>' + mode +
                    '<script src=boxedwine-shell.js></script><script src=boxedwine.js async></script></body>')
                runners.append({'mode': mode, 'label': mode, 'source': runtime})
            root_id = build_site.webgl_build_identity.root_identity(root)
            reports = {root.name: {'archive': root_id['archive'],
                       'dlls': {'wined3d.dll': root_id['webgl_wined3d']}}}
            identities = build_site.demo_build_identities(source, runners, reports, commit='a' * 40)
            demos = build_site.discover_demos(source)
            demos[0]['filesystemVersion'] = '53'
            build_site.update_demos(base / 'site', 'branch', 'branch', '1', source,
                                   runners, 5, demos=demos, build_identities=identities)
            self.assertNotIn('buildIdentities', demos[0], 'Do not mutate the caller\'s input manifest')
            output = base / 'site/demos/build/branch/1'
            stored = json.loads((output / 'graphics-builds.json').read_text())['builds']
            self.assertEqual(identities, stored)
            page = (output / 'index.html').read_text(encoding='utf-8')
            latest = (base / 'site/demos/index.html').read_text(encoding='utf-8')
            for html in (page, latest):
                self.assertIn('id="demo-search"', html)
                self.assertIn('FS 53', html)
                self.assertNotIn('@@', html)
                self.assertEqual(4, html.count('<a data-mode="'))
            self.assertTrue((base / 'site/demos/fonts/DMSans400.woff2').is_file())
            script = (output / 'demo-player.js').read_text(encoding='utf-8')
            self.assertIn(root_id['archive']['sha256'], script)
            self.assertIn(demos[0]['archive']['revision'], script)
            self.assertTrue((output / 'demo-player.css').is_file())
            self.assertTrue((output / 'demo-bridge.js').is_file())
            for runner in runners:
                mode = runner['mode']
                player = (output / mode / 'boxedwine.html').read_text(encoding='utf-8')
                self.assertIn('../demo-player.js', player)
                self.assertIn('id="demo-progress"', player)
                self.assertIn('id="system-progress"', player)
                self.assertNotIn('@@', player)
                frame = next((output / mode).glob('runner-*.html'))
                digest = hashlib.sha256(frame.read_bytes()).hexdigest()
                self.assertIn(f'data-runtime="runner-{digest}.html"', player)
                content = frame.read_text(encoding='utf-8')
                self.assertLess(content.index('boxedwine-shell.js'), content.index('../demo-bridge.js'))
                self.assertLess(content.index('../demo-bridge.js'), content.index('boxedwine.js async'))
                self.assertNotIn('demo-bridge.js', (runner['source'] / 'boxedwine.html').read_text())
                value = stored[mode][root.name]
                self.assertIn('buildid=' + value['id'], page)
                self.assertIn('buildid=' + value['id'], latest)
                self.assertEqual(build_site.webgl_build_identity.runtime_identity(output / mode), value['runtime'])
                self.assertEqual(build_site.webgl_build_identity.root_identity(output / mode / root.name), value['filesystem'])

            old_app = (output / 'st/game.zip').read_bytes()
            create_zip(root, {build_site.webgl_build_identity.WINE_DLL: b'new fixture DLL'})
            create_zip(source / 'game.zip', {'game.exe': b'new fixture game'})
            updated_root = build_site.webgl_build_identity.root_identity(root)
            updated_reports = {root.name: {'archive': updated_root['archive'],
                'dlls': {'wined3d.dll': updated_root['webgl_wined3d']}}}
            updated = build_site.demo_build_identities(source, runners, updated_reports, commit='a' * 40)
            build_site.update_demos(base / 'site', 'branch', 'branch', '2', source,
                                   runners, 5, demos=demos, build_identities=updated)
            for runner in runners:
                mode = runner['mode']
                self.assertEqual(root_id, build_site.webgl_build_identity.root_identity(output / mode / root.name))
                self.assertEqual(old_app, (output / mode / 'game.zip').read_bytes())
                self.assertNotEqual(stored[mode][root.name]['id'], updated[mode][root.name]['id'])

    def test_stale_root_validation_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            root = base / 'root.zip'
            create_zip(root, {build_site.webgl_build_identity.WINE_DLL: b'fixture'})
            with self.assertRaisesRegex(ValueError, 'changed after validation'):
                build_site.demo_build_identities(base, [], {root.name: {'archive': {'sha256': '0' * 64}}})

    def test_generated_identity_replaces_an_extra_parameter(self):
        demo = {'zip': 'game.zip', 'program': 'game.exe', 'urlParams': [('buildid', 'stale')],
                'buildIdentities': {'st': 'bwgl-reviewed'}}
        for url in (build_site.build_demo_launch_url('st', demo),
                    build_site.demo_launch_url('branch', '1', 'st', demo)):
            self.assertEqual(['bwgl-reviewed'], parse_qs(urlsplit(url).query)['buildid'])


if __name__ == "__main__":
    unittest.main()
