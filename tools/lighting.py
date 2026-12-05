"""Preserve atlas-space lightmap UVs without changing the geometry format."""
from pathlib import Path
import shutil
import struct
import numpy as np

HEADER = struct.Struct('<8sI')
MAGIC = b'ALDUV2V1'


def sidecar(path, extension):
    return Path(str(path) + extension)


def read_uv(path, vertex_count):
    raw = path.read_bytes()
    if len(raw) != HEADER.size + vertex_count * 8 or HEADER.unpack_from(raw) != (MAGIC, vertex_count):
        raise ValueError(f'Invalid lightmap UV file: {path}')
    values = np.frombuffer(raw, '<f4', offset=HEADER.size).reshape(-1, 2)
    if not np.isfinite(values).all():
        raise ValueError('Non-finite lightmap UV')
    return values


class LightUVs:
    def __init__(self, base, vertex_count, materials):
        self.base = base
        self.materials = materials
        source = sidecar(base, '.lightuv')
        self.active = source.is_file()
        self.chunks = [read_uv(source, vertex_count)] if self.active else []
        self.valid = 0
        self.missing = 0

    def append(self, geometry, instances):
        if not self.active:
            return
        choices = self.materials.submesh_choices(instances)
        for sub, triangles in enumerate(geometry.triangles):
            if not triangles.size:
                continue
            # Same sorted vertex remapping as recover.place().
            used = np.unique(triangles)
            result = np.full((len(used), 2), -1, dtype='<f4')
            options = choices[sub]
            if len(options) == 1 and None not in options:
                material = next(iter(options))
                if material.lightmap and geometry.light_uv is not None:
                    sx, sy, ox, oy = material.lightmap_uv
                    values = geometry.light_uv[used] * (sx, sy) + (ox, oy)
                    valid = np.isfinite(values).all(axis=1) & (values >= -0.001).all(axis=1) & (values <= 1.001).all(axis=1)
                    # Avoid sampling between valid and sentinel UVs on a triangle.
                    # Reject an invalid slot as a whole; ordinary lighting remains.
                    if valid.all():
                        result[:] = np.clip(values, 0, 1)
                        self.valid += len(used)
                    else:
                        self.missing += len(used)
                elif material.lightmap:
                    self.missing += len(used)
            self.chunks.append(result)

    def save(self, output, vertex_count):
        path = sidecar(output, '.lightuv')
        if self.active:
            if sum(len(chunk) for chunk in self.chunks) != vertex_count:
                raise ValueError('Lightmap UV count does not match merged geometry')
            tmp = sidecar(path, '.tmp')
            with tmp.open('wb') as stream:
                stream.write(HEADER.pack(MAGIC, vertex_count))
                for chunk in self.chunks:
                    stream.write(chunk.astype('<f4', copy=False).tobytes())
            tmp.replace(path)
            print(f'Recovered lightmap UVs: {self.valid} valid; {self.missing} missing/outside atlas')
        else:
            path.unlink(missing_ok=True)
        source = sidecar(self.base, '.lighting')
        target = sidecar(output, '.lighting')
        if source.is_file():
            shutil.copyfile(source, target)
        else:
            target.unlink(missing_ok=True)
