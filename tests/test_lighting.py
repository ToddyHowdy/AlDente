"""Verify baked atlas UVs, draw assignment, legacy geometry, and native loading."""
import csv
from dataclasses import replace
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import numpy as np

from test_materials import FIELDS, base_capture
from test_recovery import geometry, instance, r
from lighting import HEADER, MAGIC, read_uv
from material_audit import audit
from materials import DrawRanges

NATIVE = None


class LightingTests(unittest.TestCase):
    def test_lightmap_merge(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp) / 'base.ald'
            out = base.with_suffix('.recovered.ald')
            legacy = Path(temp) / 'legacy.ald'
            base_capture(base)
            atlas = np.array([[.1,.2],[.4,.5],[.7,.8]], dtype='<f4')
            g = replace(geometry(), light_uv=atlas)
            rows = [replace(instance(), status='batch', id='b1'), replace(instance(), status='batch', id='b2'),
                    replace(instance(), id='ordinary')]
            r.merge(base, rows, {'road': [g]}, legacy)
            Path(str(base)+'.lightuv').write_bytes(HEADER.pack(MAGIC,3)+atlas.tobytes())
            Path(str(base)+'.lighting').write_text('ALDLIGHT1\n0 1 0 1 1 1 1 0 .2 .3 .4 0 .2 .2 .2 0 .1 .1 .1 0\n')
            textures = Path(str(base)+'.textures'); textures.mkdir()
            (textures/'1.rgba').write_bytes(struct.pack('<II',1,1)+bytes([255,255,255,255]))
            (textures/'2.rgba').write_bytes(struct.pack('<II',1,1)+bytes([64,90,120,128]))
            with Path(str(base)+'.materials.tsv').open('w', newline='') as stream:
                writer = csv.writer(stream, delimiter='\t')
                writer.writerow(FIELDS+['lightmap','lsx','lsy','lox','loy'])
                for ident, first, count, st in [('native',0,3,(1,1,0,0)),('b1',-1,0,(.2,.3,.4,.5)),
                                               ('b2',-1,0,(.5,.4,.1,.2)),('ordinary',-1,0,(.5,.5,.1,.2))]:
                    writer.writerow([ident,0,first,count,1,1,1,0,0,1,1,1,-1,'','',2,*st])
            r.merge(base, rows, {'road': [g]}, out)
            self.assertEqual(legacy.read_bytes(),out.read_bytes())
            uv=read_uv(Path(str(out)+'.lightuv'),9)
            np.testing.assert_allclose(uv[:3],atlas)
            np.testing.assert_allclose(uv[3:6],atlas) # already atlas-space batch UVs
            np.testing.assert_allclose(uv[6:],atlas*.5+[.1,.2])
            self.assertEqual(audit(base)['shader_triangles']['lightmap'],3)
            if NATIVE:
                def inspect():
                    return subprocess.run([NATIVE,str(out)],text=True,capture_output=True)
                result=inspect(); self.assertEqual(result.returncode,0,result.stderr)
                self.assertIn('Baked lightmap triangles: 3; captured scene lighting: yes',result.stdout)
                (textures/'2.rgba').unlink()
                result=inspect(); self.assertEqual(result.returncode,0,result.stderr)
                self.assertIn('Baked lightmap triangles: 0',result.stdout)
                self.assertIn('Texture fallback:',result.stderr)
                self.assertEqual(audit(base)['missing_texture_ids'],[2])
                Path(str(out)+'.lightuv').write_bytes(b'bad')
                self.assertNotEqual(inspect().returncode,0)

    def test_conflicting_lightmaps_do_not_remove_albedo(self):
        with tempfile.TemporaryDirectory() as temp:
            base=Path(temp)/'base.ald'
            with Path(str(base)+'.materials.tsv').open('w',newline='') as stream:
                writer=csv.writer(stream,delimiter='\t'); writer.writerow(FIELDS+['lightmap'])
                for name, lm in [('a',2),('b',3)]:
                    writer.writerow([name,0,-1,0,1,1,1,0,0,1,1,1,-1,'','',lm])
            draws=DrawRanges(base)
            draws.add_geometry(0,replace(geometry(),light_uv=np.zeros((3,2))),
                [replace(instance(),status='batch',id='a'),replace(instance(),status='batch',id='b')])
            self.assertEqual(draws.conflicts,0)
            self.assertEqual(draws.ranges[0][2].texture,1)
            self.assertEqual(draws.ranges[0][2].lightmap,0)

    def test_ambiguous_uv_preserves_geometry(self):
        a=replace(geometry(),light_uv=np.zeros((3,2)))
        b=replace(geometry(),light_uv=np.ones((3,2)))
        found,status=r.choose(instance(),[a,b])
        self.assertEqual(status,'recovered')
        self.assertIsNone(found.light_uv)


if __name__=='__main__':
    if len(sys.argv)>1: NATIVE=sys.argv.pop(1)
    unittest.main()
