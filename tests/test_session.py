import json
from pathlib import Path
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import session
import geometry_cache as cache
from recover import Geometry


class SessionTests(unittest.TestCase):
    def test_events(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            session.atomic_text(root / '00000001.event', 'loading\nTrack A\n')
            session.atomic_text(root / '00000002.event', 'capture\na.ald\n')
            (root / '00000003.event.tmp').write_text('capture\nb.ald\n')
            self.assertEqual(session.latest_event(root, 0), (2, 'capture', 'a.ald'))
            self.assertIsNone(session.latest_event(root, 2))
            session.atomic_text(root / '00000004.event', 'loading\nTrack B\n')
            self.assertEqual(session.latest_event(root, 2), (4, 'loading', 'Track B'))

    def test_capture_validation(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            for name in ('../bad.ald', '/tmp/bad.ald', 'bad.recovered.ald', 'bad.ald'):
                with self.assertRaises(ValueError):
                    session.capture_path(root, name)
            for suffix in ('', '.live', '.meshes.tsv'):
                (root / ('good.ald' + suffix)).touch()
            self.assertEqual(session.capture_path(root, 'good.ald'), root / 'good.ald')

    def test_session_switch_and_cancel(self):
        # Fake the game and viewer, but exercise real child processes and the
        # supervisor's exact disk protocol. A slow old capture must be canceled.
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            exports = root / 'exports'
            exports.mkdir()
            (root / 'tools').mkdir()
            (root / 'tools/recover.py').write_text(
                'import sys,time\nfrom pathlib import Path\n'
                'p=Path(sys.argv[2])\n'
                'if p.stem=="old": time.sleep(10)\n'
                'p.with_suffix(".recovered.ald").write_text("done")\n')
            viewer = root / 'viewer'
            viewer.write_text('#!/usr/bin/env python3\n'
                'import sys,time\nfrom pathlib import Path\n'
                'p=Path(sys.argv[2]); until=time.monotonic()+8\n'
                'while time.monotonic()<until:\n'
                '    if p.read_text().startswith("ready\\n") and "new.recovered.ald" in p.read_text(): sys.exit(0)\n'
                '    time.sleep(.05)\n'
                'sys.exit(1)\n')
            viewer.chmod(0o755)
            for name in ('old', 'new'):
                for suffix in ('', '.live', '.meshes.tsv'):
                    (exports / (name + '.ald' + suffix)).touch()
            def fake_game():
                request = exports / '.session/request.txt'
                deadline = time.monotonic() + 5
                while not request.exists() and time.monotonic() < deadline:
                    time.sleep(.02)
                if not request.exists(): return
                directory = request.parent / request.read_text().strip()
                session.atomic_text(directory / '00000001.event', 'capture\nold.ald\n')
                time.sleep(.4)
                session.atomic_text(directory / '00000002.event', 'loading\nNext track\n')
                session.atomic_text(directory / '00000003.event', 'capture\nnew.ald\n')
            thread = threading.Thread(target=fake_game)
            thread.start()
            try:
                with patch.object(session, 'ROOT', root):
                    self.assertEqual(session.supervise(root, exports, viewer, [], None), 0)
            finally:
                thread.join()
            self.assertFalse((exports / 'old.recovered.ald').exists())
            self.assertTrue((exports / 'new.recovered.ald').exists())
            self.assertFalse((exports / '.session/request.txt').exists())

    def test_cache_roundtrip(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'data.npz'
            vertices = np.eye(3, dtype=np.float32)
            uv = np.zeros((3, 2), dtype=np.float32)
            mesh = Geometry('test', vertices, vertices, uv, [np.array([[0, 1, 2]], dtype=np.uint32)], ((0, 3),), np.zeros(6), vertices, uv)
            cache.write_cache(path, {'mesh': [mesh], 'empty': []})
            result = cache.read_cache(path, {'mesh', 'empty'})
            self.assertEqual(result['mesh'][0].fingerprint(), mesh.fingerprint())
            np.testing.assert_array_equal(result['mesh'][0].light_uv, uv)
            self.assertEqual(result['empty'], [])

    def test_cache_hit_and_asset_change(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            bundle = root / 'bundle'
            bundle.write_bytes(b'old')
            calls = []
            def scan(game, names, paths):
                calls.append(paths)
                return {'a': []}, []
            with patch.object(cache, 'version', return_value='test'):
                cache.cached_candidates(root, {'a'}, [bundle], root / 'cache', scan)
                cache.cached_candidates(root, {'a'}, [bundle], root / 'cache', scan)
                self.assertEqual(len(calls), 1)
                bundle.write_bytes(b'new size')
                cache.cached_candidates(root, {'a'}, [bundle], root / 'cache', scan)
                self.assertEqual(len(calls), 2)


if __name__ == '__main__':
    unittest.main()
