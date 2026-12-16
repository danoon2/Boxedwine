import io
import unittest
import zipfile

import fix_mc2_load as mc2


class LoadRecoveryTests(unittest.TestCase):
    def setUp(self):
        before = b'MOUSEDOWN=0,552,438\nMOUSEUP=0,552,438\nWAIT=5\n'
        after = b'\nMOVETO=164,416\n'
        self.original = before + b'SCREENSHOT=144,390,145,9,mission-hud.png' + after
        self.expected = (before + b'WHILEWAITING=5,LBUTTON,552,438\n'
                         b'SCREENSHOT=144,390,145,9,mission-hud.png\nWHILEWAITING=0' + after)
        self.scripts = dict.fromkeys(mc2.RECORDINGS, self.original)
        self.scripts[mc2.ADRENO] = self.expected

    def replacements(self):
        with zipfile.ZipFile(io.BytesIO(), 'w') as archive:
            for path, data in self.scripts.items():
                archive.writestr(path, data)
            return mc2.replacements(archive)

    def test_retries_only_while_waiting_for_the_hud(self):
        self.scripts[mc2.PREFIX + 'install/script.txt'] = b'install'
        changes = self.replacements()
        self.assertEqual(len(changes), 5)
        self.assertNotIn(mc2.ADRENO, changes)
        self.assertEqual(changes, dict.fromkeys(mc2.RECORDINGS, self.expected))
        with self.assertRaises(ValueError):
            mc2.patch_recording(self.expected)

    def test_rejects_unexpected_timing_or_missing_adreno_recovery(self):
        with self.assertRaises(ValueError):
            mc2.patch_recording(self.original.replace(b'WAIT=5', b'WAIT=2'))
        self.scripts[mc2.ADRENO] = self.original
        with self.assertRaises(ValueError):
            self.replacements()

    def test_rejects_unrecognized_profiles(self):
        self.scripts[mc2.PREFIX + 'profiles/native-other/play/script.txt'] = self.original
        with self.assertRaises(ValueError):
            self.replacements()
