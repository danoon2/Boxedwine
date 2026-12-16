#!/usr/bin/env python3
"""Report a browser worker's capacity and recent complete case durations."""
import argparse
import ctypes
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

GIB = 1024 ** 3


def capacity(cpus, memory_bytes, max_slots=None):
    if cpus < 1 or memory_bytes < 1:
        raise ValueError('CPU count and physical memory must be positive')
    cpu_limit = cpus // 2 + 1
    ram_limit = memory_bytes // (4 * GIB)
    result = dict(logical_cpus=cpus, memory_bytes=memory_bytes,
                cpu_limit=cpu_limit, ram_limit=ram_limit,
                slots=max(1, min(cpu_limit, ram_limit)))
    if max_slots is not None:
        if type(max_slots) is not int or max_slots < 1:
            raise ValueError('Maximum browser slots must be a positive integer')
        result['slot_cap'] = max_slots
        result['slots'] = min(result['slots'], max_slots)
    return result


def cache_space(cache, manifest):
    """Budget for missing downloads and one archive's worth of new app overlays."""
    free = shutil.disk_usage(cache if cache.is_dir() else cache.parent).free
    growth = 0 if (cache / 'prepared.json').is_file() else manifest['assets']['size']
    for name, pin in [('automation-assets.zip', manifest['assets']), ('filesystem.zip', manifest['filesystem'])]:
        path = cache / name
        # A replacement is written in full before the old file is removed.
        # Size is only an estimate here. Preparation still verifies hashes.
        if not path.is_file() or path.stat().st_size != pin['size']:
            growth += pin['size']
    return dict(disk_free_bytes=free, cache_growth_bytes=growth)


def physical_memory():
    if sys.platform == 'win32':
        class MemoryStatus(ctypes.Structure):
            _fields_ = [('length', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [
                (name, ctypes.c_uint64) for name in ('total_physical', 'available_physical',
                    'total_page_file', 'available_page_file', 'total_virtual',
                    'available_virtual', 'available_extended_virtual')]
        status = MemoryStatus()
        status.length = ctypes.sizeof(status)
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GlobalMemoryStatusEx.argtypes = [ctypes.POINTER(MemoryStatus)]
        kernel.GlobalMemoryStatusEx.restype = ctypes.c_int
        if not kernel.GlobalMemoryStatusEx(ctypes.byref(status)):
            raise ctypes.WinError(ctypes.get_last_error())
        return status.total_physical
    if sys.platform.startswith('linux'):
        match = re.search(r'^MemTotal:\s+(\d+)\s+kB$', Path('/proc/meminfo').read_text(), re.M)
        if not match:
            raise ValueError('Cannot read MemTotal from /proc/meminfo')
        return int(match.group(1)) * 1024
    if sys.platform == 'darwin':
        return int(subprocess.check_output(['sysctl', '-n', 'hw.memsize'], text=True).strip())
    raise ValueError('Browser workers require Windows, Linux or macOS')


def recent_durations(root, current_build):
    """Latest result per case from up to three prior builds, including retries.

    Read only completed case summaries, never active logs/browser profiles.
    A failed case's full elapsed time is useful: slow retries also extend CI.
    """
    durations, sources = {}, {}
    if not root.is_dir():
        return durations, sources
    builds = sorted((p for p in root.iterdir() if p.is_dir() and p.name.isdigit()
                     and int(p.name) < current_build), key=lambda p: int(p.name), reverse=True)
    for build in builds[:3]:
        for path in sorted(build.glob('*/*/results.json')):
            try:
                rows = json.loads(path.read_text())
                if not isinstance(rows, list):
                    continue
                for row in rows:
                    target, app = row['target'], row['app']
                    if target not in ('st', 'mt', 'jit', 'mtjit') or not isinstance(app, str):
                        continue
                    if type(row.get('passed')) is not bool or not row.get('attempts'):
                        continue
                    samples = [phase['seconds'] for attempt in row['attempts'] for phase in attempt]
                    if not samples or any(type(s) not in (int, float) or not math.isfinite(s) or s < 0 for s in samples):
                        continue
                    seconds = sum(samples)
                    key = target + '/' + app
                    if seconds > 0 and key not in durations:
                        durations[key] = round(seconds, 2)
                        sources[key] = int(build.name)
            except (OSError, ValueError, TypeError, KeyError):
                # A missing/truncated historical artifact is not a current test failure.
                continue
    return durations, sources


def main():
    from run_emscripten_automation import load_manifest

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--results', type=Path, required=True)
    parser.add_argument('--build', type=int, required=True)
    parser.add_argument('--max-slots', type=int, default=os.environ.get('BOXEDWINE_EMSCRIPTEN_MAX_SLOTS') or None)
    args = parser.parse_args()
    result = capacity(os.cpu_count() or 1, physical_memory(), args.max_slots)
    manifest = load_manifest(Path(__file__).with_name('emscripten-automation.json'))
    result.update(cache_space(args.results.parent / 'automation-assets', manifest))
    result['case_seconds'], result['history_builds'] = recent_durations(args.results, args.build)
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
