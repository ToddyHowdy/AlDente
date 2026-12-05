"""Translate Unity material slots into draw ranges for the existing ALDENTE1 mesh.

The vertex layout remains unchanged; terrain uses its color channel for blend weights.
Unmapped or conflicting slots use the
original preview color instead of guessing at a material assignment.
"""
from collections import defaultdict
import csv
from dataclasses import dataclass, replace
import math
from pathlib import Path


@dataclass(frozen=True)
class Material:
    texture: int = 0
    sx: float = 1
    sy: float = 1
    ox: float = 0
    oy: float = 0
    r: float = 1
    g: float = 1
    b: float = 1
    cutoff: float = -1

    green: int = 0
    blue: int = 0
    green_uv: tuple = (1, 1, 0, 0)
    blue_uv: tuple = (1, 1, 0, 0)

    lightmap: int = 0
    lightmap_uv: tuple = (1, 1, 0, 0)

    def extended_fields(self):
        return (*self.fields(), self.green, self.blue, *self.green_uv, *self.blue_uv)

    def fields(self):
        return (self.texture, self.sx, self.sy, self.ox, self.oy,
                self.r, self.g, self.b, self.cutoff)


class DrawRanges:
    def __init__(self, base):
        self.base = base
        self.source = Path(str(base) + '.materials.tsv')
        self.active = self.source.is_file()
        self.by_object = defaultdict(dict)
        self.ranges = []
        self.conflicts = 0
        self.unassigned = 0
        if not self.active:
            return
        with self.source.open(encoding='utf-8', newline='') as stream:
            for row in csv.DictReader(stream, delimiter='\t'):
                sub, first, count = (int(row[k]) for k in ('submesh', 'first', 'count'))
                material = Material(int(row['texture']), *(float(row[k]) for k in
                    ('sx', 'sy', 'ox', 'oy', 'r', 'g', 'b', 'cutoff')),
                    int(row.get('green') or 0), int(row.get('blue') or 0),
                    tuple(float(row.get(k) or default) for k, default in zip(('gsx','gsy','gox','goy'), (1,1,0,0))),
                    tuple(float(row.get(k) or default) for k, default in zip(('bsx','bsy','box','boy'), (1,1,0,0))),
                    int(row.get('lightmap') or 0),
                    tuple(float(row.get(k) or default) for k, default in zip(('lsx','lsy','lox','loy'), (1,1,0,0))))
                if (sub < 0 or material.texture < 0 or material.texture > 100000
                        or not all(math.isfinite(x) for x in material.extended_fields())
                        or not all(0 <= x <= 100000 for x in (material.green, material.blue, material.lightmap))
                        or not all(math.isfinite(x) for x in material.lightmap_uv)
                        or not (material.cutoff in (-3, -4, -5, -6, -7) or -1 <= material.cutoff <= 1)
                        or (material.cutoff in (-3, -5, -6) and not all((material.texture, material.green, material.blue)))
                        or (material.cutoff == -7 and not material.texture)):
                    raise ValueError('Invalid material record')
                if first >= 0:
                    if count <= 0 or first % 3 or count % 3:
                        raise ValueError('Invalid native draw range')
                    self.ranges.append((first, count, material))
                else:
                    slots = self.by_object[row['id']]
                    if sub in slots and slots[sub] != material:
                        slots[sub] = None
                    else:
                        slots[sub] = material

    def submesh_choices(self, instances):
        choices = defaultdict(set)
        for instance in instances:
            for sub, material in self.by_object.get(instance.id, {}).items():
                # Static batching normally bakes atlas transforms into UV1.
                # Ignore per-renderer ST when comparing already-combined slots.
                if material is not None and instance.status == 'batch':
                    material = replace(material, lightmap_uv=(1, 1, 0, 0))
                if material is not None and not material.lightmap:
                    material = replace(material, lightmap_uv=(1, 1, 0, 0))
                choices[sub].add(material)
        # Conflicting atlas assignments must not break an otherwise valid material.
        for sub, options in choices.items():
            if len(options) > 1 and None not in options:
                without_light = {replace(m, lightmap=0, lightmap_uv=(1,1,0,0)) for m in options}
                if len(without_light) == 1:
                    choices[sub] = without_light
        return choices

    def terrain_submeshes(self, instances):
        choices = self.submesh_choices(instances)
        return {sub for sub, options in choices.items()
                if len(options) == 1 and None not in options and next(iter(options)).cutoff in (-3, -5)}

    def add_geometry(self, first, geometry, instances):
        """Use exactly the index ordering of recover.place; no geometry changes."""
        if not self.active:
            return
        choices = self.submesh_choices(instances)
        for sub, triangles in enumerate(geometry.triangles):
            count = triangles.size
            if not count:
                continue
            options = choices[sub]
            if len(options) == 1 and None not in options:
                material = next(iter(options))
                if material.lightmap and getattr(geometry, 'light_uv', None) is None:
                    material = replace(material, lightmap=0)
                self.ranges.append((first, count, material))
            elif options:
                self.conflicts += 1
            else:
                self.unassigned += 1
            first += count

    def save(self, output, total_indices):
        sidecar = Path(str(output) + '.draws')
        if not self.active:
            # Never keep a stale sidecar when re-running recovery on an old capture.
            sidecar.unlink(missing_ok=True)
            return
        # Normally both captures share a directory. Use an absolute folder for
        # explicit --output in another directory, rather than copying all pixels.
        folder = Path(str(self.base) + '.textures').resolve()
        folder_name = folder.name if output.resolve().parent == folder.parent else str(folder)
        previous = 0
        lighting = any(m.lightmap for _, _, m in self.ranges)
        extended = lighting or any(m.cutoff in (-3, -4, -5, -6, -7) for _, _, m in self.ranges)
        lines = ['ALDMAT3' if lighting else ('ALDMAT2' if extended else 'ALDMAT1'), folder_name]
        for first, count, material in sorted(self.ranges, key=lambda x: x[0]):
            if first < previous or first + count > total_indices:
                raise ValueError('Overlapping or out-of-range material draws')
            previous = first + count
            fields = material.extended_fields() if extended else material.fields()
            if lighting:
                fields = (*fields, material.lightmap)
            lines.append(' '.join(map(str, (first, count, *fields))))
        temp = sidecar.with_suffix('.draws.tmp')
        temp.write_text('\n'.join(lines) + '\n', encoding='utf-8')
        temp.replace(sidecar)
        print(f'Materials: {len(self.ranges)} draw ranges; {self.conflicts} conflicting and '
              f'{self.unassigned} unassigned recovered submeshes.')
        terrain = sum(count // 3 for _, count, m in self.ranges if m.cutoff in (-3, -5))
        sky = sum(count // 3 for _, count, m in self.ranges if m.cutoff == -4)
        uv_terrain = sum(count // 3 for _, count, m in self.ranges if m.cutoff == -5)
        print(f'Terrain triangles: {terrain} (UV: {uv_terrain}); sky triangles: {sky}')
        water = sum(count // 3 for _, count, m in self.ranges if m.cutoff == -6)
        falls = sum(count // 3 for _, count, m in self.ranges if m.cutoff == -7)
        print(f'Water triangles: {water}; waterfall triangles: {falls}')
        baked = sum(count // 3 for _, count, m in self.ranges if m.lightmap)
        print(f'Baked lightmap triangles: {baked}')
        print(f'Texture assignments: {sidecar}')
