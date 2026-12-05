import base64
import csv
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from material_audit import audit


class AuditTests(unittest.TestCase):
    def test_texture_coverage_and_inventory(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp) / 'scene.ald'
            recovered = base.with_suffix('.recovered.ald')
            recovered.write_bytes(struct.pack('<8sIII', b'ALDENTE1', 1, 10, 15))
            folder = Path(temp) / 'pixels'
            folder.mkdir()
            (folder / '1.rgba').write_bytes(b'fake')
            Path(str(recovered) + '.draws').write_text('ALDMAT1\npixels\n0 3 1\n3 6 0\n9 3 2\n')
            encode = lambda x: base64.b64encode(x.encode()).decode()
            with Path(str(base) + '.materials.tsv').open('w', newline='') as stream:
                writer = csv.writer(stream, delimiter='\t')
                writer.writerow(['texture', 'shader_b64', 'property_b64', 'material_b64', 'inventory_b64'])
                writer.writerow([1, encode('GKHD/Test'), encode('_MainTex'), encode('Road'), encode('_MainTex=Road')])
                writer.writerow([0, encode('GKHD/Test'), '', encode('Grass'), encode('_Custom=Grass')])
            report = audit(base)
            self.assertEqual(report['triangles'], {'texture_file_present': 1, 'no_texture': 2, 'missing_texture_file': 1, 'no_draw_assignment': 1})
            self.assertEqual(report['missing_texture_ids'], [2])
            self.assertTrue(report['inventory_available'])
            self.assertEqual(report['materials'][1]['texture_properties'], '_Custom=Grass')


if __name__ == '__main__':
    unittest.main()
