"""Dynamic ownership must survive offline recovery without changing geometry."""
from pathlib import Path
import sys
import tempfile
import unittest
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import recover as r
from test_recovery import geometry, instance


class DynamicRangeTests(unittest.TestCase):
    def test_merge_native_and_deferred(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td) / 'base.ald'
            out = Path(td) / 'out.ald'
            v, i = r.place(instance(), geometry())
            base.write_bytes(r.HEADER.pack(b'ALDENTE1', 1, len(v), len(i), 0, *([0]*6)) + v.tobytes() + i.tobytes())
            token = 'ab' * 16
            Path(str(base) + '.live').write_text(f'ALDLIVE1\n{token}\n0\n')
            source = Path(str(base) + '.objects')
            target = Path(str(out) + '.objects')
            source.write_text(f'ALDOBJ01\n{token}\n3\n1 9 0 3 1\n2 1 0 0 0\n3 7 0 0 0\n')
            skin = Path(str(base) + '.skins')
            recovered_skin = Path(str(out) + '.skins')
            skin.write_text(f'ALDSKIN1\n{token}\n1\n1 0 3\n')
            r.merge(base, [instance()], {'road': [geometry()]}, out)
            self.assertEqual(recovered_skin.read_bytes(), skin.read_bytes())
            self.assertEqual(target.read_text(), f'ALDOBJ01\n{token}\n3\n1 9 0 3 1\n2 1 3 3 0\n3 7 0 0 0\n')
            np.testing.assert_array_equal(r.read_capture(out)[2][:3], i)
            source.unlink()
            skin.unlink()
            r.merge(base, [instance()], {'road': [geometry()]}, out)
            self.assertFalse(target.exists())
            self.assertFalse(recovered_skin.exists())

    def test_wrong_session_rejected(self):
        from object_ranges import recover_object_ranges
        with tempfile.TemporaryDirectory() as td:
            base = Path(td) / 'base.ald'; out = Path(td) / 'out.ald'
            Path(str(base) + '.live').write_text(f'ALDLIVE1\n{"aa"*16}\n0\n')
            Path(str(base) + '.objects').write_text(f'ALDOBJ01\n{"bb"*16}\n0\n')
            with self.assertRaisesRegex(ValueError, 'different capture'):
                recover_object_ranges(base, out, {}, 0, 0)


if __name__ == '__main__':
    unittest.main()
