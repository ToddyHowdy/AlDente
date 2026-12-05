#!/usr/bin/env python3
"""Recover unreadable Unity mesh instances without modifying the game installation.

The runtime manifest supplies placement; UnityPy supplies local-space geometry.
All candidate matching and coordinate conversion are independent of UnityPy so
that they can be tested using synthetic data.
"""
from __future__ import annotations

import argparse
import base64
import csv
from dataclasses import dataclass, replace
from collections import defaultdict
import gc
import hashlib
import json
from pathlib import Path
import struct
import sys

import numpy as np

from materials import DrawRanges

HEADER = struct.Struct('<8s4I6f')
MAX_VERTICES = 8_000_000
MAX_INDICES = 24_000_000


@dataclass
class Instance:
    status: str
    id: str
    object_path: str
    name: str
    vertex_count: int
    submeshes: tuple
    bounds: np.ndarray
    world: np.ndarray
    colors: np.ndarray
    shaders: str


@dataclass
class Geometry:
    source: str
    positions: np.ndarray
    normals: np.ndarray
    uv: np.ndarray
    triangles: list[np.ndarray]
    signature: tuple
    bounds: np.ndarray
    vertex_colors: np.ndarray | None = None
    light_uv: np.ndarray | None = None

    def fingerprint(self):
        digest = hashlib.sha256()
        for array in [self.positions, self.normals, self.uv, *self.triangles]:
            digest.update(str(array.shape).encode())
            digest.update(array.tobytes())
        return digest.hexdigest()


def decode(text):
    return base64.b64decode(text, validate=True).decode('utf-8')


def floats(text):
    return np.array([float(x) for x in text.split(',')] if text else [], dtype=np.float64)


def read_manifest(path):
    with path.open(encoding='utf-8', newline='') as stream:
        for row in csv.DictReader(stream, delimiter='\t'):
            signature = tuple(tuple(int(x) if x != '?' else None for x in item.split(':'))
                              for item in row['submeshes'].split(',') if item)
            yield Instance(row['status'], row['id'], decode(row['object_b64']), decode(row['mesh_b64']),
                           int(row['vertices']), signature, floats(row['bounds']),
                           floats(row['matrix']).reshape(4, 4), floats(row['colors']).reshape(-1, 3),
                           decode(row['shaders_b64']))


def read_capture(path):
    raw = path.read_bytes()
    if len(raw) < HEADER.size:
        raise ValueError('Truncated capture header')
    header = HEADER.unpack_from(raw)
    magic, version, nv, ni, camera = header[:5]
    if (magic != b'ALDENTE1' or version != 1 or camera not in (0, 1)
            or nv > MAX_VERTICES or ni > MAX_INDICES or ni % 3
            or len(raw) != HEADER.size + nv * 44 + ni * 4):
        raise ValueError('Invalid capture header or length')
    vertices = np.frombuffer(raw, '<f4', nv * 11, HEADER.size).reshape(-1, 11)
    indices = np.frombuffer(raw, '<u4', ni, HEADER.size + nv * 44)
    if not np.isfinite(vertices).all() or not np.isfinite(header[5:]).all() or (ni and indices.max() >= nv):
        raise ValueError('Invalid base capture data')
    return header, vertices, indices


def matches(instance, geometry):
    if len(geometry.positions) != instance.vertex_count or len(geometry.signature) != len(instance.submeshes):
        return False
    for expected, actual in zip(instance.submeshes, geometry.signature):
        if any(a is not None and a != b for a, b in zip(expected, actual)):
            return False
    # Unity's serialized mesh bounds can differ slightly after compression.
    return np.allclose(instance.bounds, geometry.bounds, rtol=0.005, atol=0.005)


def choose(instance, candidates):
    unique = {}
    for candidate in candidates:
        if matches(instance, candidate):
            key = candidate.fingerprint()
            if key not in unique:
                unique[key] = candidate
            else:
                existing = unique[key]
                # Identical visible meshes can have different secondary UVs.
                # Preserve geometry and omit ambiguous baked lighting.
                if not np.array_equal(existing.light_uv, candidate.light_uv):
                    unique[key] = replace(existing, light_uv=None)
    if len(unique) == 1:
        return next(iter(unique.values())), 'recovered'
    return None, 'ambiguous' if unique else 'no-match'


def decode_geometry(asset, source, handler_type):
    handler = handler_type(asset)
    handler.process()
    positions = np.asarray(handler.m_Vertices, dtype='<f4')
    if positions.ndim != 2 or positions.shape[1] != 3 or not len(positions):
        raise ValueError('Missing vertex positions')
    def channel(values, width):
        if values is None or len(values) != len(positions):
            return np.zeros((len(positions), width), dtype='<f4')
        return np.asarray(values, dtype='<f4')[:, :width].copy()
    normals = channel(handler.m_Normals, 3)
    uv = channel(handler.m_UV0, 2)
    raw_light_uv = getattr(handler, 'm_UV1', None)
    light_uv = None
    if raw_light_uv is not None and len(raw_light_uv) == len(positions):
        values = np.asarray(raw_light_uv, dtype='<f4')
        if values.ndim == 2 and values.shape[1] >= 2 and np.isfinite(values[:, :2]).all():
            light_uv = values[:, :2].copy()
    raw_colors = getattr(handler, 'm_Colors', None)
    colors = None
    if raw_colors is not None and len(raw_colors) == len(positions):
        values = np.asarray(raw_colors, dtype='<f4')
        if values.ndim == 2 and values.shape[1] >= 3 and np.isfinite(values).all():
            colors = np.clip(values[:, :3], 0, 1).copy()
    # Use decoded index buffer, but respect each serialized submesh's baseVertex.
    # UnityPy's get_triangles() currently does not apply that offset itself.
    indices = np.asarray(handler.m_IndexBuffer if handler.m_IndexBuffer is not None else [], dtype=np.int64)
    width = 2 if handler.m_Use16BitIndices else 4
    triangles, signature = [], []
    for sub in asset.m_SubMeshes:
        topology, count = int(sub.topology), int(sub.indexCount)
        signature.append((topology, count))
        if topology != 0:  # only triangle topology matches the existing viewer
            triangles.append(np.empty((0, 3), dtype='<u4'))
            continue
        start = int(sub.firstByte) // width
        if int(sub.firstByte) % width or count % 3 or start < 0 or count < 0 or start + count > len(indices):
            raise ValueError('Invalid submesh index range')
        part = indices[start:start + count] + int(getattr(sub, 'baseVertex', 0) or 0)
        if len(part) and (part.min() < 0 or part.max() >= len(positions)):
            raise ValueError('Submesh index outside vertex array')
        triangles.append(part.astype('<u4').reshape(-1, 3))
    bounds = asset.m_LocalAABB
    center, extent = bounds.m_Center, bounds.m_Extent
    bounds = np.array([center.x, center.y, center.z, extent.x, extent.y, extent.z])
    if not all(np.isfinite(a).all() for a in (positions, normals, uv, bounds)):
        raise ValueError('Non-finite asset geometry')
    return Geometry(source, positions, normals, uv, triangles, tuple(signature), bounds, colors, light_uv)


def asset_candidates(game, names, bundles=None):
    """Decode only wanted assets, one bundle at a time (including extensionless bundles)."""
    import UnityPy
    from UnityPy.helpers.MeshHelper import MeshHandler
    from scan_bundles import bundle_paths
    paths = list(bundles) if bundles else list(bundle_paths(game, True))
    if not paths:
        raise ValueError('No Unity bundles found')
    candidates = {name: [] for name in names}
    errors = []
    seen = 0
    for path in paths:
        print(f'Scanning {path}', flush=True)
        env = None
        try:
            env = UnityPy.load(str(path))
            for obj in env.objects:
                if obj.type.name != 'Mesh':
                    continue
                seen += 1
                source = f'{path}:{obj.assets_file.name}:{obj.path_id}'
                try:
                    mesh = obj.read()
                    if mesh.m_Name in names:
                        candidates[mesh.m_Name].append(decode_geometry(mesh, source, MeshHandler))
                except Exception as exc:
                    errors.append(f'{source}: {type(exc).__name__}: {exc}')
        except Exception as exc:
            errors.append(f'{path}: {type(exc).__name__}: {exc}')
        finally:
            # Keep decoded NumPy arrays, not entire decompressed bundles.
            obj = mesh = None
            env = None
            gc.collect()
    print(f'Scanned {seen} mesh assets; decoded {sum(map(len, candidates.values()))} candidates; {len(errors)} errors.', flush=True)
    for error in errors[:10]:
        print('Asset error:', error, file=sys.stderr)
    return candidates, errors


def place(instance, geometry, terrain_submeshes=()):
    """Apply Unity world transform, inverse-transpose normals, and Z reflection."""
    world = instance.world
    linear = world[:3, :3]
    determinant = np.linalg.det(linear)
    if not np.isfinite(world).all() or abs(determinant) < 1e-12:
        raise ValueError('Singular/non-finite transform')
    position = geometry.positions @ linear.T + world[:3, 3]
    normal = geometry.normals @ np.linalg.inv(linear)
    lengths = np.linalg.norm(normal, axis=1)
    np.divide(normal, lengths[:, None], out=normal, where=lengths[:, None] > 1e-12)
    position[:, 2] *= -1
    normal[:, 2] *= -1
    vertices, indices, offset = [], [], 0
    for sub, triangles in enumerate(geometry.triangles):
        if not len(triangles):
            continue
        used, remapped = np.unique(triangles, return_inverse=True)
        color = instance.colors[sub] if sub < len(instance.colors) else np.array([.65, .72, .8])
        colors = np.tile(color, (len(used), 1))
        if sub in terrain_submeshes:
            if geometry.vertex_colors is not None:
                colors = geometry.vertex_colors[used]
            else:
                colors = np.tile([0, 1, 0], (len(used), 1))
                print(f'Warning: {geometry.source} submesh {sub} has no vertex colors; grass fallback', file=sys.stderr)
        vertices.append(np.column_stack((position[used], normal[used], colors, geometry.uv[used])).astype('<f4'))
        remapped = remapped.reshape(-1, 3)
        if determinant >= 0:
            remapped = remapped[:, [0, 2, 1]]
        indices.append((remapped.ravel() + offset).astype('<u4'))
        offset += len(used)
    if not vertices:
        raise ValueError('No triangle submeshes')
    result = np.concatenate(vertices), np.concatenate(indices)
    if not np.isfinite(result[0]).all():
        raise ValueError('Non-finite transformed vertices')
    return result


def batch_key(instance):
    return (instance.name, instance.vertex_count, instance.submeshes)


def resolve_batches(instances, candidates, append, on_geometry=None, terrain_slots=None):
    """Render a combined mesh once, not once per renderer referencing it.

    This is whole-batch geometry recovery. The legacy manifest does not contain
    the per-renderer submesh start/count, so visibility and material assignment
    cannot be reconstructed exactly. Use a neutral tint for the entire batch.
    """
    groups = defaultdict(list)
    for row_index, instance in enumerate(instances):
        if instance.status == 'batch':
            groups[batch_key(instance)].append((row_index, instance))
    outcomes, summaries = {}, []
    for key, rows in groups.items():
        representative = rows[0][1]
        geometry, result = choose(representative, candidates.get(representative.name, []))
        source = None
        added_vertices = added_triangles = 0
        if geometry is None:
            result = 'batch-' + result
        elif not all(matches(instance, geometry) for _, instance in rows):
            result = 'batch-inconsistent-bounds'
        elif not all(np.allclose(instance.world, representative.world, rtol=0, atol=1e-4)
                     for _, instance in rows):
            # A different matrix might represent a different batch root. Do not
            # guess, or duplicate the full track at every object position.
            result = 'batch-inconsistent-transform'
        else:
            try:
                neutral = np.tile([.65, .72, .8], (len(geometry.triangles), 1))
                group_instances = [instance for _, instance in rows]
                terrain = terrain_slots(group_instances) if terrain_slots else ()
                v, i = place(replace(representative, colors=neutral), geometry, terrain)
                first = append(v, i)
                if on_geometry is not None:
                    on_geometry(first, geometry, [instance for _, instance in rows])
                result = 'batch-recovered'
                source = geometry.source
                added_vertices, added_triangles = len(v), len(i) // 3
            except (ValueError, np.linalg.LinAlgError) as exc:
                result = f'batch-placement-failed: {exc}'
        summaries.append(dict(mesh=key[0], runtime_rows=len(rows), status=result,
                              source=source, added_vertices=added_vertices,
                              added_triangles=added_triangles,
                              world_matrix=representative.world.tolist()))
        for row_index, _ in rows:
            outcomes[row_index] = (result, source)
        print(f'{key[0]}: {result}; {len(rows)} references, {added_triangles} triangles added', flush=True)
    return outcomes, summaries


def merge(base, instances, candidates, output, asset_errors=()):
    instances = list(instances)
    header, base_vertices, base_indices = read_capture(base)
    vertices, indices = [base_vertices], [base_indices]
    nv, ni = len(base_vertices), len(base_indices)
    materials = DrawRanges(base)
    from lighting import LightUVs
    lighting = LightUVs(base, nv, materials)

    def assign_geometry(first, geometry, group):
        materials.add_geometry(first, geometry, group)
        lighting.append(geometry, group)

    def append(v, i):
        nonlocal nv, ni
        if nv + len(v) > MAX_VERTICES or ni + len(i) > MAX_INDICES:
            raise ValueError('Capture size limit reached')
        first = ni
        vertices.append(v)
        indices.append(i + np.uint32(nv))
        nv += len(v)
        ni += len(i)
        return first

    batch_outcomes, batch_summaries = resolve_batches(instances, candidates, append, assign_geometry, materials.terrain_submeshes)
    rows = []
    recovered_ranges = {}
    for row_index, instance in enumerate(instances):
        result, source = instance.status, None
        if result == 'batch':
            result, source = batch_outcomes[row_index]
        elif result == 'recover':
            geometry, result = choose(instance, candidates.get(instance.name, []))
            if geometry is not None:
                try:
                    v, i = place(instance, geometry, materials.terrain_submeshes([instance]))
                    first = append(v, i)
                    assign_geometry(first, geometry, [instance])
                    source = geometry.source
                    recovered_ranges[instance.id] = (first, len(i))
                except (ValueError, np.linalg.LinAlgError) as exc:
                    result = f'placement-failed: {exc}'
        rows.append(dict(status=result, object=instance.object_path, mesh=instance.name,
                         id=instance.id, source=source, shaders=instance.shaders,
                         vertices=instance.vertex_count, submeshes=instance.submeshes))
    report = output.with_suffix('.report.json')
    totals = {}
    for row in rows:
        totals[row['status']] = totals.get(row['status'], 0) + 1
    report.write_text(json.dumps(dict(totals=totals, vertices=nv, triangles=ni // 3,
                                      objects=rows, asset_errors=list(asset_errors),
                                      batch_groups=batch_summaries,
                                      batch_mode="whole-mesh; active submesh ranges unverified"), indent=2), encoding='utf-8')
    print(json.dumps(totals, indent=2))
    print(f'Report: {report}')
    if not nv or not ni:
        raise ValueError('No geometry available; see report')
    temporary = output.with_suffix('.ald.tmp')
    with temporary.open('wb') as stream:
        stream.write(HEADER.pack(*header[:2], nv, ni, *header[4:]))
        for chunk in vertices:
            stream.write(chunk.astype('<f4', copy=False).tobytes())
        for chunk in indices:
            stream.write(chunk.astype('<u4', copy=False).tobytes())
    temporary.replace(output)
    materials.save(output, ni)
    lighting.save(output, nv)
    # Recovery appends geometry; all original player index ranges remain valid.
    live_source = Path(str(base) + '.live')
    live_output = Path(str(output) + '.live')
    if live_source.is_file():
        temporary_live = Path(str(live_output) + '.tmp')
        temporary_live.write_bytes(live_source.read_bytes())
        temporary_live.replace(live_output)
    else:
        live_output.unlink(missing_ok=True)
    from object_ranges import recover_object_ranges
    recover_object_ranges(base, output, recovered_ranges, len(base_indices), ni)
    # Original vertex order is preserved; baked skin ranges need no remapping.
    skin_source = Path(str(base) + '.skins')
    skin_output = Path(str(output) + '.skins')
    if skin_source.is_file():
        temporary_skin = Path(str(skin_output) + '.tmp')
        temporary_skin.write_bytes(skin_source.read_bytes())
        temporary_skin.replace(skin_output)
    else:
        skin_output.unlink(missing_ok=True)
    print(f'Saved {output}: {nv} vertices, {ni // 3} triangles')
    return totals


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path, help='Garfield Kart installation directory')
    parser.add_argument('capture', type=Path, help='Fresh F8 .ald capture from the updated bridge')
    parser.add_argument('--output', type=Path, help='Defaults to <capture>.recovered.ald')
    parser.add_argument('--bundle', type=Path, action='append', help='Limit scan to a specific asset bundle; repeat as needed')
    parser.add_argument('--cache-dir', type=Path, help='Optional bounded cache of decoded mesh candidates')
    args = parser.parse_args()
    if not args.capture.is_file():
        parser.error(f'Capture is not a file: {args.capture}')
    if args.bundle and any(not p.is_file() for p in args.bundle):
        parser.error('Each --bundle must point to an existing file')
    output = args.output or args.capture.with_suffix('.recovered.ald')
    if output.resolve() == args.capture.resolve():
        parser.error('Output must differ from the original capture')
    try:
        instances = list(read_manifest(Path(str(args.capture) + '.meshes.tsv')))
        names = {i.name for i in instances if i.status in ('recover', 'batch')}
        if names and args.cache_dir:
            from geometry_cache import cached_candidates
            candidates, errors = cached_candidates(args.game, names, args.bundle, args.cache_dir, asset_candidates)
        else:
            candidates, errors = asset_candidates(args.game, names, args.bundle) if names else ({}, [])
        merge(args.capture, instances, candidates, output, errors)
    except (OSError, ValueError, ImportError) as exc:
        print(f'Recovery failed: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
