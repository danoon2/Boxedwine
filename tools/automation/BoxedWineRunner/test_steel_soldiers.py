from pathlib import Path
import struct
import tempfile
import unittest
import zipfile

import fix_steel_soldiers as steel
import package_assets


class SteelSoldiersTests(unittest.TestCase):
    def setUp(self):
        self.before = (b'PRESSDURATION=500\nSCREENSHOT=203,6,35,10,game-ui.png\n'
                       b'KEYDOWN=74\nKEYUP=74\nWAIT=2\nKEYDOWN=19\nKEYUP=19\n'
                       b'SCREENSHOT=275,250,91,57,base-3d.png\n')
        self.after = (b'KEYDOWN=41\nKEYUP=41\nSCREENSHOT=283,276,74,13,mission-menu.png\n'
                      b'MOVETO=320,282\n')
        self.original = self.before + b'KEYDOWN=19\nKEYUP=19\n' + self.after

    def test_verify_both_states_and_restore_key_duration(self):
        updated = steel.patch_recording(self.original)
        self.assertEqual(updated, self.before +
                         b'SCREENSHOT=297,131,36,10,paused-state.png\n'
                         b'PRESSDURATION=2000\nKEYDOWN=19\nKEYUP=19\nPRESSDURATION=500\n'
                         b'SCREENSHOT=203,6,35,10,game-ui.png\n' + self.after)
        for other in (updated, self.original.replace(b'game-ui.png', b'other.png')):
            with self.assertRaises(ValueError):
                steel.patch_recording(other)

    def test_package_adds_metal_reference_only(self):
        image = steel.REFERENCE.read_bytes()
        self.assertEqual(image[:8], b'\x89PNG\r\n\x1a\n')
        self.assertEqual(struct.unpack('>II', image[16:24]), (36, 10))
        with tempfile.TemporaryDirectory() as tmp:
            src, dst, jar = [Path(tmp) / n for n in ('old.zip', 'new.zip', 'runner.jar')]
            jar.write_bytes(b'runner')
            script = steel.PLAY + 'script.txt'
            other = script.replace('webgl-metal', 'webgl-default')
            with zipfile.ZipFile(src, 'w') as z:
                z.writestr(script, self.original)
                z.writestr(other, b'unchanged')
            package_assets.package(src, dst, jar,
                                   recordings={script: steel.patch_recording(self.original)},
                                   references={steel.PLAY + 'paused-state.png': image})
            with zipfile.ZipFile(dst) as z:
                self.assertEqual(z.read(other), b'unchanged')
                self.assertEqual(z.read(steel.PLAY + 'paused-state.png'), image)
                self.assertEqual(z.read(script), steel.patch_recording(self.original))

    def test_references_cannot_overwrite_or_cross_profiles(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, jar = Path(tmp) / 'old.zip', Path(tmp) / 'runner.jar'
            jar.write_bytes(b'runner')
            script = steel.PLAY + 'script.txt'
            existing = steel.PLAY + 'game-ui.png'
            with zipfile.ZipFile(src, 'w') as z:
                z.writestr(script, self.original)
                z.writestr(existing, b'existing')
            for i, name in enumerate((existing, existing.replace('webgl-metal', 'webgl-default'),
                                      steel.PLAY + '../new.png', steel.PLAY + 'new.txt')):
                with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'new PNG'):
                    package_assets.package(src, Path(tmp) / f'new-{i}.zip', jar,
                                           recordings={script: steel.patch_recording(self.original)},
                                           references={name: steel.REFERENCE.read_bytes()})
