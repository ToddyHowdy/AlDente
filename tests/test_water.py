"""Synthetic water capture tests: no Unity assets or GPU needed."""
import csv
from dataclasses import replace
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_materials import FIELDS
from test_recovery import geometry, instance, r
from materials import DrawRanges
from material_audit import audit

NATIVE = None


class WaterTests(unittest.TestCase):
    def test_water_and_waterfall_recovery(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp) / 'water.ald'
            out = base.with_suffix('.recovered.ald')
            legacy = Path(temp) / 'legacy.ald'
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, 0, 0, 0, *([0]*6)))
            lake = replace(instance(), status='batch', id='1')
            fall = replace(instance(), status='batch', id='2', name='fall')
            # Different source signatures for the two meshes.
            assets = {'road': [geometry('lake')], 'fall': [geometry('fall')]}
            r.merge(base, [lake, fall], assets, legacy)
            textures = Path(str(base) + '.textures')
            textures.mkdir()
            for i in range(1, 5):
                (textures / f'{i}.rgba').write_bytes(struct.pack('<II', 1, 1) + bytes([128, 128, 128, 255]))
            with Path(str(base) + '.materials.tsv').open('w', newline='') as stream:
                writer = csv.writer(stream, delimiter='\t')
                writer.writerow(FIELDS + 'green blue gsx gsy gox goy bsx bsy box boy'.split())
                writer.writerow(['1', 0, -1, 0, 1, .08, .08, 0, 0, 1, 1, 1, -6, '', '', 2, 3, .2, .3, 0, 0, .4, .5, 0, 0])
                writer.writerow(['2', 0, -1, 0, 4, 1, 1, 0, 0, 1, 1, 1, -7, '', '', 0, 0, 1, 1, 0, 0, 1, 1, 0, 0])
            r.merge(base, [lake, fall], assets, out)
            self.assertEqual(legacy.read_bytes(), out.read_bytes())
            result = audit(base)
            self.assertEqual(result['shader_triangles'], {'water': 1, 'waterfall': 1})
            self.assertEqual(result['triangles']['texture_file_present'], 2)
            self.assertEqual(result['missing_texture_ids'], [])
            if NATIVE:
                def inspect():
                    result = subprocess.run([NATIVE, str(out)], text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    return result.stdout + result.stderr
                self.assertIn('Textures: 4', inspect())
                self.assertIn('Linear data textures: 3', inspect())
                self.assertIn('Water triangles: 1; waterfall triangles: 1', inspect())
                (textures / '3.rgba').unlink()
                self.assertIn('Incomplete water draw', inspect())
                self.assertIn('Water triangles: 0; waterfall triangles: 1', inspect())
                self.assertEqual(audit(base)['missing_texture_ids'], [3])

    def test_incomplete_water_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp) / 'bad.ald'
            with Path(str(base) + '.materials.tsv').open('w', newline='') as stream:
                writer = csv.writer(stream, delimiter='\t')
                writer.writerow(FIELDS + ['green', 'blue'])
                writer.writerow(['1', 0, 0, 3, 1, 1, 1, 0, 0, 1, 1, 1, -6, '', '', 2, 0])
            with self.assertRaises(ValueError):
                DrawRanges(base)


if __name__ == '__main__':
    if len(sys.argv) > 1:
        NATIVE = sys.argv.pop(1)
    unittest.main()
