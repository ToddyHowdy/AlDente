"""Synthetic recovery tests; no proprietary meshes or UnityPy installation required."""
import base64
import json
from pathlib import Path
import sys
import tempfile
import unittest
from types import SimpleNamespace as NS

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import recover as r


def geometry(source='test', displacement=0):
    p = np.array([[0, 0, 0], [1, 0, 0], [0, 1, displacement]], dtype='<f4')
    n = np.tile([0, 0, 1], (3, 1)).astype('<f4')
    uv = np.zeros((3, 2), dtype='<f4')
    return r.Geometry(source, p, n, uv, [np.array([[0, 1, 2]], dtype='<u4')], ((0, 3),), np.array([.5, .5, 0, .5, .5, 0]))


def instance(world=None):
    return r.Instance('recover', '1', 'root/track', 'road', 3, ((0, 3),), geometry().bounds,
                      np.eye(4) if world is None else world, np.array([[.4, .5, .6]]), 'Standard')


class RecoveryTests(unittest.TestCase):
    def test_duplicates_and_ambiguity(self):
        self.assertEqual(r.choose(instance(), [geometry('a'), geometry('b')])[1], 'recovered')
        self.assertEqual(r.choose(instance(), [geometry('a'), geometry('b', 1)])[1], 'ambiguous')
        self.assertEqual(r.choose(instance(), [])[1], 'no-match')
        wrong = geometry(); wrong.signature = ((0, 6),)
        self.assertEqual(r.choose(instance(), [wrong])[1], 'no-match')

    def test_world_transform_and_winding(self):
        world = np.diag([2., 3., 4., 1.]); world[:3, 3] = [10, 20, 30]
        v, i = r.place(instance(world), geometry())
        np.testing.assert_allclose(v[:, :3], [[10, 20, -30], [12, 20, -30], [10, 23, -30]])
        np.testing.assert_allclose(v[:, 3:6], [[0, 0, -1]] * 3)
        np.testing.assert_array_equal(i, [0, 2, 1])
        world[0, 0] = -2
        _, i = r.place(instance(world), geometry())
        np.testing.assert_array_equal(i, [0, 1, 2])

    def test_submesh_base_vertex(self):
        vec = lambda *xyz: NS(**dict(zip('xyz', xyz)))
        asset = NS(m_SubMeshes=[NS(topology=0, indexCount=3, firstByte=0, baseVertex=1)],
                   m_LocalAABB=NS(m_Center=vec(0, 0, 0), m_Extent=vec(1, 1, 1)))
        class Handler:
            def __init__(self, _):
                self.m_Vertices = [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]]
                self.m_Normals = self.m_UV0 = None
                self.m_IndexBuffer = [0, 1, 2]
                self.m_Use16BitIndices = True
            def process(self): pass
        g = r.decode_geometry(asset, 'fixture', Handler)
        np.testing.assert_array_equal(g.triangles[0], [[1, 2, 3]])

    def test_manifest_and_merge(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); base = root / 'base.ald'; out = root / 'result.ald'
            v, i = r.place(instance(), geometry())
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, len(v), len(i), 1, 1, 2, 3, 0, 0, -1) + v.tobytes() + i.tobytes())
            b64 = lambda x: base64.b64encode(x.encode()).decode()
            manifest = root / 'manifest.tsv'
            manifest.write_text('status\tid\tobject_b64\tmesh_b64\tvertices\tsubmeshes\tbounds\tmatrix\tcolors\tshaders_b64\n' + '\t'.join(['recover', '1', b64('root\tname'), b64('road'), '3', '0:3', '.5,.5,0,.5,.5,0', ','.join(map(str, np.eye(4).ravel())), '.4,.5,.6', b64('Standard')]) + '\n')
            rows = list(r.read_manifest(manifest)); self.assertEqual(rows[0].object_path, 'root\tname')
            r.merge(base, rows, {'road': [geometry()]}, out)
            header, result, indices = r.read_capture(out)
            self.assertEqual(header[2:4], (6, 6))
            self.assertEqual(header[4:], (1, 1., 2., 3., 0., 0., -1.))
            np.testing.assert_allclose(result[:3], result[3:])
            np.testing.assert_array_equal(indices, [0, 2, 1, 3, 5, 4])
            self.assertEqual(json.loads(out.with_suffix('.report.json').read_text())['totals'], {'recovered': 1})

    def test_live_metadata_preserved_and_stale_removed(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td) / 'base.ald'; out = Path(td) / 'out.ald'
            v, i = r.place(instance(), geometry())
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, len(v), len(i), 0, *([0]*6)) + v.tobytes() + i.tobytes())
            sidecar = Path(str(base) + '.live')
            output_sidecar = Path(str(out) + '.live')
            payload = b'ALDLIVE1\n' + b'1' * 32 + b'\n1\n0 0 0 0 0 -1 0 1 0\n1\n0 3\n'
            sidecar.write_bytes(payload)
            r.merge(base, [instance()], {'road': [geometry()]}, out)
            self.assertEqual(output_sidecar.read_bytes(), payload)
            np.testing.assert_array_equal(r.read_capture(out)[2][:3], i)
            sidecar.unlink()
            r.merge(base, [instance()], {'road': [geometry()]}, out)
            self.assertFalse(output_sidecar.exists())

    def test_static_batch_is_appended_only_once(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td) / 'base.ald'; out = Path(td) / 'out.ald'
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, 0, 0, 0, *([0]*6)))
            rows = [r.replace(instance(), status='batch', id=str(i)) for i in range(732)]
            totals = r.merge(base, rows, {'road': [geometry()]}, out)
            self.assertEqual(totals, {'batch-recovered': 732})
            header, vertices, indices = r.read_capture(out)
            self.assertEqual(header[2:4], (3, 3))
            np.testing.assert_allclose(vertices[:, 6:9], [[.65, .72, .8]] * 3)
            report = json.loads(out.with_suffix('.report.json').read_text())
            self.assertEqual(len(report['batch_groups']), 1)
            self.assertEqual(report['batch_groups'][0]['added_triangles'], 1)

    def test_static_batch_rejects_conflicting_transform(self):
        first = r.replace(instance(), status='batch')
        world = np.eye(4); world[0, 3] = 100
        second = r.replace(instance(world), status='batch')
        added = []
        results, groups = r.resolve_batches([first, second], {'road': [geometry()]},
                                             lambda v, i: added.append((v, i)))
        self.assertEqual(added, [])
        self.assertEqual(results[0][0], 'batch-inconsistent-transform')
        self.assertEqual(results[1][0], 'batch-inconsistent-transform')
        self.assertEqual(groups[0]['added_triangles'], 0)

    def test_static_batch_ambiguity_does_not_append(self):
        first = r.replace(instance(), status='batch')
        added = []
        results, _ = r.resolve_batches([first], {'road': [geometry('a'), geometry('b', 1)]},
                                        lambda v, i: added.append((v, i)))
        self.assertEqual(added, [])
        self.assertEqual(results[0][0], 'batch-ambiguous')

    def test_empty_base_and_corruption(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td) / 'base.ald'; out = Path(td) / 'out.ald'
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, 0, 0, 0, *([0]*6)))
            r.merge(base, [instance()], {'road': [geometry()]}, out)
            self.assertEqual(r.read_capture(out)[1].shape, (3, 11))
            base.write_bytes(base.read_bytes() + b'x')
            with self.assertRaises(ValueError): r.read_capture(base)


if __name__ == '__main__':
    unittest.main()
