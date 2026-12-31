from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import fix_arm_x87 as arm
import package_assets


class ArmReferenceTests(unittest.TestCase):
    def test_only_second_arm_reference_changes(self):
        script = b'VERSION=3\nSCREENSHOT=450,450,240,160,quality2.png\nDONE\n'
        with tempfile.TemporaryDirectory() as tmp:
            src, dst, jar = [Path(tmp) / n for n in ('old.zip', 'new.zip', 'runner.jar')]
            jar.write_bytes(b'runner')
            with zipfile.ZipFile(src, 'w') as archive:
                for profile in (*arm.ARM_PROFILES, 'native-nvidia', 'webgl'):
                    play = arm.PROFILES + profile + '/play/'
                    archive.writestr(play + 'script.txt', script)
                    archive.writestr(play + 'quality2.png', profile.encode())
            with patch.object(arm, 'SOURCE_SHA256', package_assets.sha256(src)):
                arm.package(src, dst, jar, {})
            with zipfile.ZipFile(dst) as archive:
                for profile in arm.ARM_PROFILES:
                    play = arm.PROFILES + profile + '/play/'
                    self.assertEqual(archive.read(play + 'script.txt'),
                                     script.replace(b'quality2.png', b'quality2-x87.png'))
                    self.assertEqual(archive.read(play + 'quality2-x87.png'), b'native-nvidia')
                    self.assertEqual(archive.read(play + 'quality2.png'), profile.encode())
                for profile in ('native-nvidia', 'webgl'):
                    play = arm.PROFILES + profile + '/play/'
                    self.assertEqual(archive.read(play + 'script.txt'), script)
                    self.assertNotIn(play + 'quality2-x87.png', archive.namelist())
