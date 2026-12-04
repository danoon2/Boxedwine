import json
from pathlib import Path
import tempfile
import unittest

from emscripten_worker_resources import GIB, capacity, recent_durations


class WorkerResourcesTest(unittest.TestCase):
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
