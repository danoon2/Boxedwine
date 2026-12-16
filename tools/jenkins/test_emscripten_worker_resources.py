import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch
import emscripten_worker_resources as resources

from emscripten_worker_resources import GIB, capacity, recent_durations


class WorkerResourcesTest(unittest.TestCase):
    def test_space_for_cold_cache_and_cached_downloads(self):
        manifest = dict(assets=dict(size=4 * GIB), filesystem=dict(size=GIB // 4))
        with tempfile.TemporaryDirectory() as temporary:
            cache = Path(temporary) / 'automation-assets'
            with patch.object(resources.shutil, 'disk_usage', return_value=Mock(free=3 * GIB)):
                space = resources.cache_space(cache, manifest)
            self.assertEqual(space['disk_free_bytes'], 3 * GIB)
            self.assertEqual(space['cache_growth_bytes'], 8 * GIB + GIB // 4)
            self.assertFalse(cache.exists())
            cache.mkdir()
            manifest = dict(assets=dict(size=10), filesystem=dict(size=4))
            (cache / 'automation-assets.zip').write_bytes(b'a' * 10)
            (cache / 'filesystem.zip').write_bytes(b'short')
            self.assertEqual(resources.cache_space(cache, manifest)['cache_growth_bytes'], 14)
            (cache / 'filesystem.zip').write_bytes(b'root')
            (cache / 'prepared.json').write_text('{}')
            self.assertEqual(resources.cache_space(cache, manifest)['cache_growth_bytes'], 0)

    def test_node_cap_can_reduce_but_not_exceed_capacity(self):
        self.assertEqual(capacity(28, 96 * GIB, 8)['slots'], 8)
        self.assertEqual(capacity(28, 96 * GIB, 8)['slot_cap'], 8)
        self.assertEqual(capacity(28, 96 * GIB, 99)['slots'], 15)
        self.assertEqual(capacity(28, 2 * GIB, 8)['slots'], 1)
        for invalid in (0, -1, True):
            with self.assertRaises(ValueError):
                capacity(28, 96 * GIB, invalid)

    def test_windows_physical_memory(self):
        def fill(pointer):
            status = pointer._obj
            self.assertEqual(status.length, 64)
            status.total_physical = 96 * GIB
            return 1
        api = Mock()
        api.GlobalMemoryStatusEx.side_effect = fill
        with patch.object(resources.sys, 'platform', 'win32'), patch.object(resources.ctypes, 'WinDLL', return_value=api, create=True):
            self.assertEqual(resources.physical_memory(), 96 * GIB)
        self.assertEqual(capacity(28, 96 * GIB)['slots'], 15)

    def test_actual_workers_and_limits(self):
        self.assertEqual(capacity(28, 65607656 * 1024)['slots'], 15)
        self.assertEqual(capacity(8, 15857312 * 1024)['slots'], 3)
        self.assertEqual(capacity(10, 24 * GIB)['slots'], 6)
        self.assertEqual(capacity(2, 128 * GIB)['slots'], 2)
        self.assertEqual(capacity(64, 2 * GIB)['slots'], 1)
        with self.assertRaises(ValueError):
            capacity(0, GIB)

    def test_latest_completed_case_includes_retry_cost(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            def write(build, seconds, passed=True):
                path = root / str(build) / 'jit' / 'demo' / 'results.json'
                path.parent.mkdir(parents=True)
                path.write_text(json.dumps([dict(target='jit', app='demo', passed=passed,
                    attempts=[[dict(seconds=s)] for s in seconds])]))
                return path
            write(54, [999])
            write(55, [10])
            write(56, [30, 20, 40], False)
            write(57, [1])  # Current build must not affect its own ordering.
            durations, sources = recent_durations(root, 57)
            self.assertEqual(durations, {'jit/demo': 90})
            self.assertEqual(sources, {'jit/demo': 56})
            write(58, [2]).write_text('{unfinished')
            self.assertEqual(recent_durations(root, 59)[0], {'jit/demo': 1})

    def test_missing_and_invalid_history(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self.assertEqual(recent_durations(root / 'missing', 57), ({}, {}))
            path = root / '56' / 'st' / 'demo' / 'results.json'
            path.parent.mkdir(parents=True)
            for row in [dict(target='st', app='demo', attempts=[[dict(seconds=1)]]),
                        dict(target='st', app='demo', passed=True, attempts=[[dict(seconds=float('nan'))]])]:
                path.write_text(json.dumps([row]))
                self.assertEqual(recent_durations(root, 57), ({}, {}))


if __name__ == '__main__':
    unittest.main()
