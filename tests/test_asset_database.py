import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import asset_database as assets
import geometry_cache
from recover import Geometry


def mesh(source):
    p = np.eye(3, dtype=np.float32)
    uv = np.zeros((3, 2), dtype=np.float32)
    return Geometry(source, p, p, uv, [np.array([[0, 1, 2]], dtype=np.uint32)], ((0, 3),), np.zeros(6), p, uv)


class AssetDatabaseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.paths = [self.root / name for name in ('scene1', 'scene2')]
        for path in self.paths:
            path.write_bytes(b'UnityFS\0fake')
        self.database = self.root / 'cache/assets.sqlite3'
        self.calls = []
        key = patch.object(assets, 'decoder_key', return_value='test-decoder')
        key.start()
        self.addCleanup(key.stop)

    def reader(self, path):
        self.calls.append(path)
        for name in ('shared', path.name):
            value = mesh(str(path) + ':' + name)
            yield name, value.source, assets.encode(value), ''

    def prepare(self):
        return assets.prepare(self.root, self.database, paths=self.paths, reader=self.reader)

    def test_roundtrip(self):
        original = mesh('sample')
        decoded = assets.decode(assets.encode(original), original.source)
        self.assertEqual(original.fingerprint(), decoded.fingerprint())
        np.testing.assert_array_equal(original.vertex_colors, decoded.vertex_colors)
        np.testing.assert_array_equal(original.light_uv, decoded.light_uv)

    def test_reuse_across_requests_and_no_scans(self):
        self.assertEqual(self.prepare(), 0)
        self.assertEqual(self.prepare(), 0)
        self.assertEqual(self.calls, self.paths)
        def unexpected_scan(*args):
            self.fail('Warm database must not rescan assets')
        for names in ({'scene1'}, {'scene2', 'shared'}, {'missing'}):
            result, errors = geometry_cache.cached_candidates(self.root, names, self.paths, self.database.parent / 'geometry', unexpected_scan)
            self.assertFalse(errors)
            self.assertEqual(set(result), names)
            if 'shared' in names:
                self.assertEqual(len(result['shared']), 2)
            if 'missing' in names:
                self.assertEqual(result['missing'], [])

    def test_only_changed_bundle_is_reprepared(self):
        self.prepare()
        self.paths[0].write_bytes(b'UnityFS\0different')
        result, fallback = assets.lookup(self.database, self.paths, {'shared'})
        self.assertEqual(fallback, [self.paths[0]])
        self.assertEqual(len(result['shared']), 1)
        self.prepare()
        self.assertEqual(self.calls, self.paths + [self.paths[0]])

    def test_named_failure_falls_back_only_for_needed_name(self):
        def reader(path):
            yield from self.reader(path)
            if path == self.paths[0]:
                yield 'broken', 'broken-source', None, 'decode error'
        self.assertEqual(assets.prepare(self.root, self.database, paths=self.paths, reader=reader), 0)
        _, fallback = assets.lookup(self.database, self.paths, {'shared'})
        self.assertEqual(fallback, [])
        _, fallback = assets.lookup(self.database, self.paths, {'broken'})
        self.assertEqual(fallback, [self.paths[0]])

    def test_partial_bundle_failure(self):
        def reader(path):
            yield from self.reader(path)
            if path == self.paths[1]:
                raise ValueError('bad bundle')
        self.assertEqual(assets.prepare(self.root, self.database, paths=self.paths, reader=reader), 1)
        result, fallback = assets.lookup(self.database, self.paths, {'shared'})
        self.assertEqual(len(result['shared']), 1)
        self.assertEqual(fallback, [self.paths[1]])

    def test_fallback_preserves_candidates(self):
        self.prepare()
        self.paths[0].write_bytes(b'UnityFS\0changed again')
        def scan(game, names, paths):
            self.assertEqual(paths, [self.paths[0]])
            return {'shared': [mesh('fallback')]}, []
        result, errors = geometry_cache.cached_candidates(self.root, {'shared'}, self.paths, self.database.parent / 'geometry', scan)
        self.assertEqual(len(result['shared']), 2)
        self.assertFalse(errors)

    def test_corrupt_blob_falls_back(self):
        self.prepare()
        with assets.connect(self.database, True) as db:
            db.execute('UPDATE meshes SET payload=? WHERE bundle=? AND name=?', (b'bad', str(self.paths[0]), 'shared'))
        result, fallback = assets.lookup(self.database, self.paths, {'shared'})
        self.assertEqual(len(result['shared']), 1)
        self.assertEqual(fallback, [self.paths[0]])

    def test_decoder_change_invalidates(self):
        self.prepare()
        with patch.object(assets, 'decoder_key', return_value='new-version'):
            _, fallback = assets.lookup(self.database, self.paths, {'shared'})
        self.assertEqual(fallback, self.paths)


if __name__ == '__main__':
    unittest.main()
