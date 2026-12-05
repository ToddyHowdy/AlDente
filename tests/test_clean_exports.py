import fcntl
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import clean_exports


class CleanupTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / 'AlDenteExports'
        self.root.mkdir()
        self.old = self.capture('Track-20261201-010000-000')
        self.new = self.capture('Track-20261202-010000-000')
        self.newest = self.capture('Other-20261203-010000-000')

    def capture(self, name):
        paths = []
        for suffix in ('.ald', '.recovered.ald', '.recovered.report.json', '.ald.live'):
            path = self.root / (name + suffix)
            path.write_bytes(b'1234')
            paths.append(path)
        textures = self.root / (name + '.ald.textures')
        textures.mkdir()
        texture = textures / '1.rgba'
        texture.write_bytes(b'1234')
        return paths + [texture, textures]

    def test_preview_and_prune_keep_two(self):
        self.assertEqual(clean_exports.cleanup(self.root), (1, 20))
        self.assertTrue(all(path.exists() for path in self.old))
        self.assertEqual(clean_exports.cleanup(self.root, apply=True), (1, 20))
        self.assertFalse(any(path.exists() for path in self.old))
        self.assertTrue(all(path.exists() for path in self.new + self.newest))

    def test_unknown_files_and_links_preserved(self):
        unknown = self.old[-1] / 'notes.txt'
        unknown.write_text('keep')
        outside = self.root.parent / 'outside'
        outside.write_text('keep')
        link = self.old[-1] / '2.rgba'
        link.symlink_to(outside)
        other = self.root / 'not-a-capture.ald'
        other.write_text('keep')
        clean_exports.cleanup(self.root, keep=0, apply=True)
        self.assertTrue(unknown.exists() and link.is_symlink() and outside.exists() and other.exists())

    def test_live_lock_refuses(self):
        session = self.root / '.session'
        session.mkdir()
        with (session / 'launcher.lock').open('a') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with self.assertRaises(RuntimeError):
                clean_exports.cleanup(self.root, apply=True)
        self.assertTrue(self.old[0].exists())

    def test_fresh_lease_refuses(self):
        session = self.root / '.session'
        session.mkdir()
        (session / 'request.txt').write_text('token')
        with self.assertRaises(RuntimeError):
            clean_exports.cleanup(self.root, apply=True)

    def test_missing_and_invalid(self):
        self.assertEqual(clean_exports.cleanup(self.root / 'missing'), (0, 0))
        with self.assertRaises(ValueError):
            clean_exports.cleanup(self.root, keep=-1)
        link = self.root.parent / 'link'
        link.symlink_to(self.root, target_is_directory=True)
        with self.assertRaises(ValueError):
            clean_exports.cleanup(link, apply=True)


if __name__ == '__main__':
    unittest.main()
