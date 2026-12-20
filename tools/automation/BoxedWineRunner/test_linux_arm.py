from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import fix_linux_arm as arm
import package_assets


class LinuxArmAssetsTests(unittest.TestCase):
    COPY = b'SCREENSHOT=324,149,311,61,completed.png\r\n'
    BEFORE = b'VERSION=3\r\nMOUSEUP=0,511,467\r\n'
    AFTER = b'MODIFIERS=1\r\nDONE\r\n'

    def test_timeout_covers_only_the_copy_step(self):
        original = self.BEFORE + self.COPY + self.AFTER
        updated = arm.extend_copy_timeout(original)
        self.assertEqual(updated, self.BEFORE + b'TIMEOUT=600\r\n' + self.COPY
                         + b'TIMEOUT=300\r\n' + self.AFTER)
        for unexpected in (updated, self.BEFORE, original + self.COPY):
            with self.assertRaises(ValueError):
                arm.extend_copy_timeout(unexpected)

    def test_asahi_copies_the_recordings_and_changes_only_the_four_scenes(self):
        sizes = [(250, 160), (240, 100), (240, 220), (220, 160)]
        with tempfile.TemporaryDirectory() as tmp:
            src, dst, jar = [Path(tmp) / n for n in ('old.zip', 'new.zip', 'runner.jar')]
            jar.write_bytes(b'runner')
            with zipfile.ZipFile(src, 'w') as archive:
                archive.writestr(arm.TROPICO, self.BEFORE + self.COPY + self.AFTER)
                for name in ('install/script.txt', 'play/script.txt', 'play/main.png'):
                    archive.writestr(arm.WEBGL + name, name.encode())
                for i in range(1, 5):
                    archive.writestr(arm.WEBGL + f'play/quality{i}.png', b'other renderer')
            with patch.object(arm, 'SOURCE_SHA256', package_assets.sha256(src)):
                arm.package(src, dst, jar, 'unit test')
            with zipfile.ZipFile(dst) as archive:
                for name in ('install/script.txt', 'play/script.txt', 'play/main.png'):
                    self.assertEqual(archive.read(arm.ASAHI + name), name.encode())
                for i, size in enumerate(sizes, 1):
                    name = f'play/quality{i}.png'
                    self.assertEqual(archive.read(arm.WEBGL + name), b'other renderer')
                    image = archive.read(arm.ASAHI + name)
                    self.assertEqual(image[:8], b'\x89PNG\r\n\x1a\n')
                    self.assertEqual(struct.unpack('>II', image[16:24]), size)

    def test_cannot_replace_an_existing_profile_or_copy_across_apps(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, jar = Path(tmp) / 'old.zip', Path(tmp) / 'runner.jar'
            jar.write_bytes(b'runner')
            with zipfile.ZipFile(src, 'w') as archive:
                archive.writestr(arm.WEBGL + 'play/script.txt', b'DONE\n')
            for i, dest in enumerate((arm.WEBGL, arm.ASAHI.replace('3dmark2001', 'other'),
                                      arm.ASAHI + '../')):
                with self.assertRaisesRegex(ValueError, 'new profile'):
                    package_assets.package(src, Path(tmp) / f'out{i}.zip', jar,
                                           profile_copies={arm.WEBGL: dest})
