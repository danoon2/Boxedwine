"""Exercise the branch SDK selector with a local stand-in for the emsdk repo."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent


@unittest.skipUnless(os.name == "posix", "Jenkins compiles web builds on Unix")
class SDKSelectionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "test checkout"
        scripts = self.root / "tools/jenkins"
        scripts.mkdir(parents=True)
        for file in ("emscripten-env.sh", "emscripten-unit-test-env.sh", "ensure-emsdk.py"):
            shutil.copy(HERE / file, scripts)
        self.pin = self.root / "project/emscripten/emsdk-version"
        self.pin.parent.mkdir(parents=True)
        self.pin.write_text("7.0.5\n")
        self.log = self.root / "commands"
        git = self.root / "git"
        git.write_text('''#!/bin/bash
set -eu
echo "$*" >> "$LOG"
dir=${!#}
mkdir "$dir"
cat > "$dir/emsdk" <<'SCRIPT'
#!/bin/bash
set -eu
echo "$*" >> "$LOG"
case "$1" in
  install) sleep 0.1; echo "$2" > version ;;
  activate) test -z "${FAIL_ACTIVATE:-}"; test "$2" = "$(cat version)" ;;
esac
SCRIPT
chmod +x "$dir/emsdk"
echo 'export EMSDK="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PATH="$EMSDK:$PATH"' > "$dir/emsdk_env.sh"
echo '#!/bin/bash
test "$1" = -dumpversion && cat "$EMSDK/version"' > "$dir/emcc"
chmod +x "$dir/emcc"
''')
        git.chmod(0o755)
        self.env = dict(HOME=str(self.root), PATH=str(self.root) + os.pathsep + os.environ["PATH"],
                        LOG=str(self.log), EM_CACHE="/legacy", BOXEDWINE_FIREFOX="/bin/sh")

    def start(self, **options):
        return subprocess.Popen([
            "bash", "-euc", 'source tools/jenkins/emscripten-unit-test-env.sh; echo "${EM_CACHE:-$EMSDK}"'
        ], cwd=self.root, env={**self.env, **options}, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True)

    def result(self, job, success=True):
        output = job.communicate(timeout=30)[0]
        self.assertEqual(success, job.returncode == 0, output)
        return output

    def test_parallel_stashes_install_once_and_switch_independently(self):
        jobs = [self.start() for _ in range(4)]
        for job in jobs:
            self.assertTrue(self.result(job).strip().endswith("/boxedwine-emsdk/7.0.5"))
        self.pin.write_text("7.0.6\n")
        self.assertTrue(self.result(self.start()).strip().endswith("/boxedwine-emsdk/7.0.6"))
        self.pin.write_text("7.0.5\n")
        self.assertTrue(self.result(self.start()).strip().endswith("/boxedwine-emsdk/7.0.5"))
        actions = self.log.read_text().splitlines()
        for version in ("7.0.5", "7.0.6"):
            self.assertEqual(1, actions.count("install " + version))
            self.assertEqual(1, actions.count("activate " + version))

    def test_invalid_version_never_starts_installation(self):
        for version in ("latest", "../5.0.7", "", "7.0.5\n7.0.6"):
            self.pin.write_text(version)
            self.result(self.start(), success=False)
        self.assertFalse(self.log.exists())

    def test_failed_activation_retries_and_wrong_override_is_rejected(self):
        self.result(self.start(FAIL_ACTIVATE="1"), success=False)
        self.result(self.start())
        previous = self.log.read_text()
        self.pin.write_text("7.0.6")
        job = self.start(BOXEDWINE_EMSDK_ROOT=str(self.root / "boxedwine-emsdk/7.0.5"))
        self.assertIn("Expected Emscripten 7.0.6", self.result(job, success=False))
        self.assertEqual(previous, self.log.read_text())


if __name__ == "__main__":
    unittest.main()
