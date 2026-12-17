"""Compile buffered-output fixtures and run them in isolated headless Firefox.

Run with the pinned emsdk activated and BOXEDWINE_FIREFOX set on macOS:
    python3 project/emscripten/test_test_runner.py -v
"""

import os
from pathlib import Path
import shlex
import shutil
import signal
import socket
import subprocess
import tempfile
import unittest
from unittest import mock


HERE = Path(__file__).resolve().parent
FIREFOX = os.environ.get("BOXEDWINE_FIREFOX", shutil.which("firefox"))
FIXTURE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <emscripten.h>

static void finish(void *status) {
    emscripten_force_exit((int)(intptr_t)status);
}

int main(int argc, char **argv) {
    int status = argc > 1 ? atoi(argv[1]) : 0;
    static char buffer[4096];
    setvbuf(stdout, buffer, _IOFBF, sizeof(buffer));
    printf("Test fixture ... OK\n");
    fflush(stdout);
    if (argc > 2) {
        // Force the troublesome ordering: the last line is produced by the
        // runtime's FS teardown, after addOnExit callbacks have already run.
        MAIN_THREAD_EM_ASM({
            const failures = $0;
            const quit = FS.quit;
            FS.quit = () => {
                quit();
                out(failures + ' tests FAILED in 0s');
            };
        }, status != 0);
        // Let earlier log requests finish before shutdown starts.
        emscripten_async_call(finish, (void *)(intptr_t)status, 100);
        emscripten_exit_with_live_runtime();
    }
    // Deliberately rely on runtime shutdown to flush the final summary.
    printf("%d tests FAILED in 0s\n", status != 0);
    return status;
}
'''


def run_emrun(command, cwd, timeout=75):
    # Firefox helpers can inherit emrun's output and hold a pipe open past
    # --kill-exit. Capture both streams without waiting for those helpers' EOF.
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as log:
        with subprocess.Popen(command, cwd=cwd, start_new_session=True,
                              stdout=log, stderr=subprocess.STDOUT) as process:
            try:
                process.wait(timeout=timeout)
            finally:
                # Only clean up this invocation's private process group.
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                except PermissionError:
                    # macOS can deny group cleanup after emrun has exited.
                    # Keep its result. On timeout, stop our own child directly
                    # so Popen can reap it without waiting for the full run.
                    if process.returncode is None:
                        process.kill()
        log.seek(0)
        return process.returncode, log.read()


@unittest.skipUnless(os.name == "posix", "requires POSIX process groups")
class EmrunProcessTests(unittest.TestCase):
    def test_helper_inheriting_output_does_not_hold_up_exit(self):
        # The runner exits with a failure summary while a browser helper still
        # owns its copy of the output descriptor.
        command = ["sh", "-c", "sleep 10 & echo '1 tests FAILED in 0s' >&2; exit 7"]
        status, output = run_emrun(command, HERE, timeout=3)
        self.assertEqual(status, 7)
        self.assertIn("1 tests FAILED in 0s", output)

    @mock.patch("os.killpg", side_effect=PermissionError)
    def test_denied_group_cleanup_preserves_runner_result(self, killpg):
        for status in (0, 7):
            with self.subTest(status=status):
                result, output = run_emrun(["sh", "-c", f"echo summary; exit {status}"], HERE)
                self.assertEqual(result, status)
                self.assertEqual(output, "summary\n")
        self.assertEqual(killpg.call_count, 2)

    @mock.patch("os.killpg", side_effect=PermissionError)
    def test_denied_group_cleanup_preserves_timeout(self, killpg):
        with mock.patch("os.kill", wraps=os.kill) as kill:
            with self.assertRaises(subprocess.TimeoutExpired):
                run_emrun(["sleep", "2"], HERE, timeout=0.1)
        killpg.assert_called_once()
        kill.assert_called_once_with(killpg.call_args.args[0], signal.SIGKILL)

    def test_runner_timeout_is_still_an_error(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            run_emrun(["sh", "-c", "echo '0 tests FAILED in 0s'; exec sleep 10"], HERE, timeout=0.5)


@unittest.skipUnless(os.name == "posix" and FIREFOX and shutil.which("emcc") and shutil.which("emrun"),
                     "requires emsdk and Firefox on Linux/macOS")
class BrowserRunnerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Snap Firefox has a private /tmp. Use a visible profile directory
        # both in Jenkins and when running the fixtures locally.
        cls.temporary = tempfile.TemporaryDirectory(prefix="boxedwine-test-runner-",
                                                    dir=os.environ.get("WORKSPACE") or Path.home())
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.root = Path(cls.temporary.name)
        fixture = cls.root / "fixture.c"
        fixture.write_text(FIXTURE)
        cls.launcher = cls.root / "browser"
        # Keep emrun's cleanup scoped to the launched process, as in Jenkins.
        cls.launcher.write_text("#!/bin/sh\nexec " + shlex.quote(FIREFOX) + ' "$@"\n')
        cls.launcher.chmod(0o700)
        for mode in ("st", "mt"):
            directory = cls.root / mode
            directory.mkdir()
            command = ["emcc", str(fixture), "-O2", "-sEXIT_RUNTIME=1", "-sFORCE_FILESYSTEM=1",
                       "--pre-js", str(HERE / "boxedwine-test-runner.js"),
                       "--shell-file", str(HERE / "shelltest.html"), "-o", str(directory / "fixture.html")]
            if mode == "mt":
                command += ["-pthread", "-sPROXY_TO_PTHREAD=1", "-sPTHREAD_POOL_SIZE=2"]
            subprocess.run(command, check=True, capture_output=True, text=True, timeout=90)

    def run_browser(self, mode, status, late_flush=False):
        with tempfile.TemporaryDirectory(dir=self.root, prefix="firefox-") as profile:
            with socket.socket() as reservation:
                reservation.bind(("127.0.0.1", 0))
                port = reservation.getsockname()[1]
            command = ["emrun", "--kill-exit", "--port", str(port),
                       "--timeout", "60", "--silence-timeout", "45", "--timeout-returncode", "124",
                       "--browser=" + str(self.launcher),
                       "--browser-args=--headless --no-remote --profile " + shlex.quote(profile) + " -url",
                       "fixture.html?" + str(status) + ("&late" if late_flush else "")]
            returncode, output = run_emrun(command, self.root / mode)
            self.assertEqual(status, returncode, output)
            self.assertIn("Test fixture ... OK\n", output)
            self.assertIn(f"{int(status != 0)} tests FAILED in 0s\n", output)
            self.assertNotIn("Bad file descriptor", output)
            self.assertNotIn("Traceback", output)

    def test_buffered_success_summary_survives_shutdown(self):
        for mode in ("st", "mt"):
            # Repeated fresh profiles exercise fast exits without cached browser state.
            for attempt in range(3):
                with self.subTest(mode=mode, attempt=attempt):
                    self.run_browser(mode, 0)

    def test_failure_summary_and_exit_code_survive_shutdown(self):
        for mode in ("st", "mt"):
            with self.subTest(mode=mode):
                self.run_browser(mode, 7)

    def test_output_from_final_filesystem_teardown_is_delivered(self):
        for mode in ("st", "mt"):
            for status in (0, 7):
                with self.subTest(mode=mode, status=status):
                    self.run_browser(mode, status, late_flush=True)


if __name__ == "__main__":
    unittest.main()
