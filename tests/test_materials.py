"""Synthetic end-to-end material recovery; no game assets are required."""
import csv
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest
from dataclasses import replace

from test_recovery import geometry, instance, r
from materials import DrawRanges

FIELDS = 'id submesh first count texture sx sy ox oy r g b cutoff shader_b64 property_b64'.split()


def write_materials(base, rows):
    with pathlib.Path(str(base) + '.materials.tsv').open('w', newline='') as stream:
        writer = csv.writer(stream, delimiter='\t')
        writer.writerow(FIELDS)
        for ident, sub, first, count, texture in rows:
            writer.writerow([ident, sub, first, count, texture, 2, 3, .25, .5, 1, .9, .8, .5, '', ''])


def base_capture(path):
    v, i = r.place(instance(), geometry())
    path.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, len(v), len(i), 0, *([0]*6)) + v.tobytes() + i.tobytes())


class MaterialTests(unittest.TestCase):
    def test_merge_preserves_geometry_and_assigns_each_batch_once(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            base, legacy, textured = (root / name for name in ('base.ald', 'legacy.ald', 'textured.ald'))
            base_capture(base)
            instances = [replace(instance(), status='batch', id='b1'), replace(instance(), status='batch', id='b2')]
            r.merge(base, instances, {'road': [geometry()]}, legacy)
            write_materials(base, [('native', 0, 0, 3, 1), ('b1', 0, -1, 0, 2), ('b2', 0, -1, 0, 2)])
            r.merge(base, instances, {'road': [geometry()]}, textured)
            self.assertEqual(legacy.read_bytes(), textured.read_bytes())
            lines = pathlib.Path(str(textured) + '.draws').read_text().splitlines()
            self.assertEqual(lines[:2], ['ALDMAT1', 'base.ald.textures'])
            self.assertEqual([line.split()[:3] for line in lines[2:]], [['0', '3', '1'], ['3', '3', '2']])

    def test_conflicting_batch_slots_fall_back(self):
        with tempfile.TemporaryDirectory() as folder:
            base = pathlib.Path(folder) / 'base.ald'
            write_materials(base, [('a', 0, -1, 0, 1), ('b', 0, -1, 0, 2)])
            draws = DrawRanges(base)
            draws.add_geometry(0, geometry(), [replace(instance(), id='a'), replace(instance(), id='b')])
            self.assertEqual(draws.ranges, [])
            self.assertEqual(draws.conflicts, 1)

    def test_overlapping_native_ranges_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            base = pathlib.Path(folder) / 'base.ald'
            write_materials(base, [('a', 0, 0, 3, 1), ('b', 0, 0, 3, 2)])
            with self.assertRaises(ValueError):
                DrawRanges(base).save(base, 3)


def check_native(executable):
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        path = root / 'capture.ald'
        base_capture(path)
        textures = root / 'textures'
        textures.mkdir()
        (textures / '7.rgba').write_bytes(struct.pack('<II', 2, 1) + bytes([255,0,0,255,0,255,0,0]))
        sidecar = pathlib.Path(str(path) + '.draws')
        def run(expected, contains):
            result = subprocess.run([executable, str(path)], text=True, capture_output=True)
            assert result.returncode == expected, result.stdout + result.stderr
            assert contains in result.stdout + result.stderr, result.stdout + result.stderr
        run(0, 'Textures: 0')
        sidecar.write_text('ALDMAT1\ntextures\n0 3 7 1 1 0 0 1 1 1 0.5\n')
        run(0, 'Textures: 1')
        (textures / '7.rgba').write_bytes(b'bad')
        run(0, 'Texture fallback:')
        sidecar.write_text('ALDMAT1\ntextures\n0 6 7 1 1 0 0 1 1 1 0.5\n')
        run(1, 'Invalid material draw range')
        sidecar.write_text('ALDMAT1\ntextures\n0 3 7 1 1 0 0 1 1 1 0.5\n0 3 7 1 1 0 0 1 1 1 0.5\n')
        run(1, 'Invalid material draw range')
        print('5 native material checks passed')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        check_native(sys.argv.pop(1))
    unittest.main()
