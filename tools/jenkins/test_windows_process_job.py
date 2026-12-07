import ctypes
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch
import windows_process_job as jobs


@unittest.skipUnless(os.name == 'nt', 'Windows job object lifecycle')
class WindowsProcessJobTest(unittest.TestCase):
    def test_cleanup_accepts_terminated_processes_still_listed_in_job(self):
        kernel = Mock()

        def query(job, kind, pointer, size, returned):
            pointer._obj.assigned = pointer._obj.count = 1
            pointer._obj.ids[0] = 424242
            return 1

        def belongs(process, job, pointer):
            pointer._obj.value = True
            return 1

        kernel.QueryInformationJobObject.side_effect = query
        kernel.OpenProcess.return_value = 123
        kernel.IsProcessInJob.side_effect = belongs
        kernel.WaitForSingleObject.return_value = 0  # Signaled: already exited.
        with patch.object(jobs, '_job', 456), patch.object(jobs.ctypes, 'WinDLL', return_value=kernel), \
                patch.object(jobs.time, 'monotonic', side_effect=[0, 1, 2, 121]):
            jobs.terminate_children()
        self.assertEqual(kernel.QueryInformationJobObject.call_count, 2)
        kernel.TerminateProcess.assert_not_called()
        self.assertEqual(kernel.CloseHandle.call_count, 2)

    def test_cleanup_finds_child_after_launcher_exits(self):
        with tempfile.TemporaryDirectory() as folder:
            script = Path(folder) / 'runner.py'
            script.write_text('''import ctypes, json, subprocess, sys, time
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from windows_process_job import contain_process_tree, terminate_children
contain_process_tree()
# The short-lived launcher leaves a child holding the profile file open.
launcher = Path(sys.argv[2]) / 'launcher.py'
locked = Path(sys.argv[2]) / 'profile.lock'
ready = Path(sys.argv[2]) / 'ready'
child = "from pathlib import Path; import sys,time; f=Path(sys.argv[1]).open('w'); Path(sys.argv[2]).write_text('ready'); time.sleep(60)"
launcher.write_text("import subprocess,sys; subprocess.Popen([sys.executable,'-c'," + repr(child) + "," + repr(str(locked)) + "," + repr(str(ready)) + "],creationflags=subprocess.CREATE_NO_WINDOW)")
process = subprocess.Popen([sys.executable,str(launcher)], creationflags=subprocess.CREATE_NO_WINDOW)
process.wait(timeout=10)
deadline=time.monotonic()+10
while not ready.exists() and time.monotonic()<deadline: time.sleep(.05)
assert ready.exists()
try: locked.unlink(); raise AssertionError('child did not hold the file')
except PermissionError: pass
terminate_children()
locked.unlink()  # All child file handles must be gone before profile cleanup.
terminate_children()  # Empty job is harmless; current runner remains alive.
print('owned descendants stopped')
''', encoding='utf-8')
            result = subprocess.run([sys.executable, str(script), str(Path(__file__).parent), folder],
                                    capture_output=True, text=True, timeout=20,
                                    creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('owned descendants stopped', result.stdout)

    def test_forced_parent_exit_kills_owned_descendants_only(self):
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
        kernel.OpenProcess.restype = ctypes.c_void_p
        kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        with tempfile.TemporaryDirectory() as folder:
            script = Path(folder) / 'parent.py'
            ready = Path(folder) / 'children.json'
            script.write_text('''import json, os, subprocess, sys, time
from pathlib import Path
sys.path.insert(0, sys.argv[2])
from windows_process_job import contain_process_tree
contain_process_tree()
contain_process_tree()  # Repeated cases reuse the same job.
child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'], creationflags=subprocess.CREATE_NO_WINDOW)
Path(sys.argv[1]).write_text(json.dumps([child.pid]))
time.sleep(60)
''', encoding='utf-8')
            sentinel = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'], creationflags=subprocess.CREATE_NO_WINDOW)
            parent = subprocess.Popen([sys.executable, str(script), str(ready), str(Path(__file__).parent)], creationflags=subprocess.CREATE_NO_WINDOW)
            handles = []
            try:
                deadline = time.monotonic() + 10
                while not ready.exists() and time.monotonic() < deadline:
                    self.assertIsNone(parent.poll(), 'job setup failed')
                    time.sleep(0.05)
                self.assertTrue(ready.exists(), 'child did not start')
                for pid in json.loads(ready.read_text()):
                    handle = kernel.OpenProcess(0x100000, False, pid)  # SYNCHRONIZE
                    self.assertTrue(handle)
                    handles.append(handle)
                parent.kill()  # No Python finally/atexit handler can run.
                parent.wait(timeout=5)
                for handle in handles:
                    self.assertEqual(kernel.WaitForSingleObject(handle, 5000), 0, 'orphaned child process')
                self.assertIsNone(sentinel.poll(), 'unrelated process was terminated')
            finally:
                for process in (parent, sentinel):
                    if process.poll() is None:
                        process.kill()
                    process.wait(timeout=5)
                for handle in handles:
                    kernel.CloseHandle(handle)


if __name__ == '__main__':
    unittest.main()
