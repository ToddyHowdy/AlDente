"""Synthetic end-to-end coverage of layered terrain. No game assets needed."""
import csv
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest
from dataclasses import replace

import numpy as np
from test_recovery import geometry, instance, r
from test_materials import FIELDS
from material_audit import audit


class TerrainTests(unittest.TestCase):
    def test_layered_recovery_and_native_loader(self):
        self.check_layered_recovery(-3)

    def test_uv_layered_recovery_and_native_loader(self):
        self.check_layered_recovery(-5)

    def check_layered_recovery(self, mode):
        with tempfile.TemporaryDirectory() as folder:
            base = pathlib.Path(folder) / 'base.ald'
            out = base.with_suffix('.recovered.ald')
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, 0, 0, 0, *([0]*6)))
            mesh = geometry()
            mesh.vertex_colors = np.eye(3, dtype='<f4')
            mesh.uv = np.array([[0,0],[.5,.25],[1,1]], dtype='<f4')
            textures = pathlib.Path(str(base) + '.textures')
            textures.mkdir()
            for i, rgba in enumerate(((255,0,0,255),(0,255,0,255),(0,0,255,255)), 1):
                (textures / f'{i}.rgba').write_bytes(struct.pack('<II', 1, 1) + bytes(rgba))
            with pathlib.Path(str(base) + '.materials.tsv').open('w', newline='') as stream:
                writer = csv.writer(stream, delimiter='\t')
                writer.writerow(FIELDS + 'green blue gsx gsy gox goy bsx bsy box boy'.split())
                writer.writerow(['1',0,-1,0,1,.1,.1,0,0,1,1,1,mode,'','',2,3,.2,.3,.4,.5,.6,.7,.8,.9])
            row = replace(instance(), status='batch')
            r.merge(base, [row], {'road':[mesh]}, out)
            _, vertices, indices = r.read_capture(out)
            np.testing.assert_array_equal(vertices[:,6:9], np.eye(3))
            np.testing.assert_array_equal(vertices[:,9:11], mesh.uv)
            np.testing.assert_array_equal(indices, [0,2,1])
            sidecar = pathlib.Path(str(out) + '.draws')
            self.assertEqual(sidecar.read_text().splitlines()[0], 'ALDMAT2')
            result = audit(base)
            self.assertEqual(result['shader_triangles'], {'terrain':1, 'terrain_uv':1} if mode == -5 else {'terrain':1})
            self.assertEqual(float(sidecar.read_text().splitlines()[2].split()[10]), mode)
            self.assertEqual(list(map(float, sidecar.read_text().splitlines()[2].split()[13:])), [.2,.3,.4,.5,.6,.7,.8,.9])
            self.assertEqual(result['triangles']['texture_file_present'], 1)
            if NATIVE:
                def inspect():
                    result = subprocess.run([NATIVE, str(out)], text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    return result.stdout + result.stderr
                self.assertIn('Textures: 3', inspect())
                self.assertIn('Terrain triangles: 1 (UV: %d)' % (mode == -5), inspect())
                (textures / '3.rgba').unlink()
                self.assertIn('Incomplete terrain draw', inspect())
                self.assertEqual(audit(base)['missing_texture_ids'], [3])

    def test_ordinary_vertices_keep_material_color(self):
        mesh = geometry()
        mesh.vertex_colors = np.eye(3, dtype='<f4')
        vertices, _ = r.place(instance(), mesh)
        np.testing.assert_allclose(vertices[:,6:9], [[.4,.5,.6]]*3)


NATIVE = None
if __name__ == '__main__':
    if len(sys.argv) > 1:
        NATIVE = sys.argv.pop(1)
    unittest.main()
