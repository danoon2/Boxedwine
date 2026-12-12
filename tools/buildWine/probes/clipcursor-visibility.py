#!/usr/bin/env python3
"""Observe real X11 cursor pixels on a private Xvfb, independently of Wine's API state."""
import argparse
import ctypes as c
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

spec = importlib.util.spec_from_file_location('capture', Path(__file__).with_name('dinput-capture-thread.py'))
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)


class CursorImage(c.Structure):
    _fields_ = [('x', c.c_short), ('y', c.c_short), ('width', c.c_ushort),
                ('height', c.c_ushort), ('xhot', c.c_ushort), ('yhot', c.c_ushort),
                ('serial', c.c_ulong), ('pixels', c.POINTER(c.c_ulong))]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wine', required=True, type=Path)
    parser.add_argument('--wineserver', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--display', default=':196')
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.wine, args.wineserver = args.wine.resolve(), args.wineserver.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    exe = args.output / 'clipcursor-visibility.exe'
    subprocess.run(['i686-w64-mingw32-gcc', '-O2', '-Wall', '-Wextra',
                    str(Path(__file__).with_suffix('.c')), '-o', str(exe), '-luser32'], check=True)
    prefix = Path(tempfile.mkdtemp(prefix='wine-prefix-', dir=args.output))
    env = dict(os.environ, WINEPREFIX=str(prefix), WINEARCH='win32',
               WINESERVER=str(args.wineserver), DISPLAY=args.display,
               WINEDLLOVERRIDES='mscoree,mshtml=', WINEDEBUG='-all')
    env.pop('WAYLAND_DISPLAY', None)
    ack = args.output / 'ack'
    ack.write_text('-1')
    log_path = args.output / 'probe.log'
    rows, references = [], {}
    x = process = None
    with (args.output / 'xvfb.log').open('w') as xvfb_log, log_path.open('w') as log:
        xvfb = subprocess.Popen(['Xvfb', args.display, '-screen', '0', '1024x768x24',
                                 '-nolisten', 'tcp'], stdout=xvfb_log, stderr=xvfb_log)
        try:
            time.sleep(1)
            if xvfb.poll() is not None: raise RuntimeError('Private Xvfb failed')
            x = capture.XInput(args.display)
            fixes = c.CDLL('libXfixes.so.3')
            fixes.XFixesGetCursorImage.argtypes = [c.c_void_p]
            fixes.XFixesGetCursorImage.restype = c.POINTER(CursorImage)

            def snapshot():
                ptr = fixes.XFixesGetCursorImage(x.display)
                if not ptr: raise RuntimeError('XFixesGetCursorImage failed')
                try:
                    cur = ptr.contents
                    pixels = [cur.pixels[i] & 0xffffffff for i in range(cur.width * cur.height)]
                    data = b''.join(p.to_bytes(4, 'little') for p in pixels)
                    return {'opaque': sum(bool(p >> 24) for p in pixels),
                            'shape': [cur.width, cur.height, cur.xhot, cur.yhot],
                            'sha256': hashlib.sha256(data).hexdigest()}
                finally:
                    x.x.XFree(ptr)

            process = subprocess.Popen([str(args.wine), str(exe), 'Z:' + str(ack)],
                                       env=env, stdout=log, stderr=subprocess.STDOUT)
            deadline = time.monotonic() + 90
            handled = set()
            while process.poll() is None and time.monotonic() < deadline:
                content = log_path.read_text(errors='replace')
                for index, name in re.findall(r'^STAGE (\d+) (\w+)$', content, re.M):
                    if index in handled: continue
                    if name == 'ready':
                        window = x.find_probe(b'Clipped cursor visibility probe')
                        if not window: continue
                        x.focus(window)
                        x.move(250, 200)
                        time.sleep(.2)
                    else:
                        # Let the app service asynchronous native cursor changes.
                        time.sleep(.2)
                        actual = snapshot()
                        if name.endswith('_reference'):
                            references[name.split('_')[0]] = actual
                            passed = actual['opaque'] > 0
                            if name == 'cross_reference':
                                passed = passed and actual != references['arrow']
                        elif 'hidden' in name or name == 'reacquired_null':
                            passed = actual['opaque'] == 0
                        else:
                            expected = references['cross' if 'cross' in name else 'arrow']
                            passed = actual == expected
                        rows.append(dict(stage=name, passed=passed, **actual))
                        print(f'{name}: {"PASS" if passed else "FAIL"} opaque={actual["opaque"]}', flush=True)
                    handled.add(index)
                    ack.write_text(index)
                time.sleep(.02)
            if process.poll() is None: raise RuntimeError('Probe timed out')
            complete = process.returncode == 0 and len(rows) == 12
            result = {'complete': complete, 'exit_code': process.returncode, 'checks': rows,
                      'passed': complete and all(r['passed'] for r in rows)}
            (args.output / 'results.json').write_text(json.dumps(result, indent=2) + '\n')
            if not complete: print(f'Probe did not complete; see {log_path}', flush=True)
            return 0 if result['passed'] else 1
        finally:
            if process and process.poll() is None: process.terminate(); process.wait(timeout=5)
            if x: x.close()
            subprocess.run([str(args.wineserver), '-k'], env=env, timeout=10, check=False)
            xvfb.terminate(); xvfb.wait(timeout=5)


if __name__ == '__main__':
    raise SystemExit(main())
