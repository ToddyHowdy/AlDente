"""Bounded, pickle-free cache of decoded asset candidates, not live scenes.

Every capture still gets its own transforms, object IDs, textures and tokens.
Bundle metadata and decoder version invalidate old candidates on game updates.
"""
from __future__ import annotations

from collections import defaultdict
import hashlib
from importlib.metadata import version
import json
import os
from pathlib import Path
import tempfile

import numpy as np

MAX_BYTES = 768 * 1024 * 1024


def cache_key(paths, names):
    import recover
    fingerprint = hashlib.sha256(Path(recover.__file__).read_bytes()).hexdigest()
    files = []
    for path in sorted(map(Path, paths)):
        stat = path.stat()
        files.append([str(path.resolve()), stat.st_size, stat.st_mtime_ns])
    payload = [1, fingerprint, version('UnityPy'), sorted(names), files]
    return hashlib.sha256(json.dumps(payload, separators=(',', ':')).encode()).hexdigest()


def write_cache(path, candidates):
    arrays = {}
    records = []
    for name in sorted(candidates):
        for geometry in candidates[name]:
            prefix = f'g{len(records)}_'
            records.append(dict(name=name, source=geometry.source, signature=geometry.signature,
                                triangles=len(geometry.triangles), colors=geometry.vertex_colors is not None,
                                light_uv=geometry.light_uv is not None))
            for field in ('positions', 'normals', 'uv', 'bounds', 'vertex_colors', 'light_uv'):
                value = getattr(geometry, field)
                if value is not None:
                    arrays[prefix + field] = value
            for i, triangles in enumerate(geometry.triangles):
                arrays[prefix + f't{i}'] = triangles
    if sum(a.nbytes for a in arrays.values()) > MAX_BYTES:
        print('Geometry cache: candidate set too large; skipping', flush=True)
        return
    arrays['metadata'] = np.frombuffer(json.dumps(records).encode(), dtype=np.uint8)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, suffix='.tmp', delete=False) as stream:
            temporary = Path(stream.name)
            np.savez(stream, **arrays)
        temporary.replace(path)
        prune(path.parent, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def read_cache(path, names):
    from recover import Geometry
    result = {name: [] for name in names}
    if path.stat().st_size > MAX_BYTES + 16 * 1024 * 1024:
        raise ValueError('Oversized cache file')
    with np.load(path, allow_pickle=False) as data:
        records = json.loads(data['metadata'].tobytes())
        for index, row in enumerate(records):
            prefix = f'g{index}_'
            def array(field):
                return data[prefix + field]
            if row['name'] not in result:
                raise ValueError('Unexpected cached mesh name')
            positions, normals, uv, bounds = [array(field) for field in ('positions', 'normals', 'uv', 'bounds')]
            n = len(positions)
            signature = tuple(tuple(item) for item in row['signature'])
            if len(signature) != row['triangles'] or positions.shape != (n, 3) or normals.shape != (n, 3) or uv.shape != (n, 2) or bounds.shape != (6,):
                raise ValueError('Invalid cached mesh dimensions')
            if not all(np.isfinite(a).all() for a in (positions, normals, uv, bounds)):
                raise ValueError('Invalid cached mesh values')
            triangles = [array(f't{i}') for i in range(len(signature))]
            for part in triangles:
                if part.ndim != 2 or part.shape[1] != 3 or part.dtype.kind != 'u' or (part.size and part.max() >= n):
                    raise ValueError('Invalid cached indices')
            colors = array('vertex_colors') if row['colors'] else None
            light_uv = array('light_uv') if row['light_uv'] else None
            if colors is not None and (colors.shape != (n, 3) or not np.isfinite(colors).all()):
                raise ValueError('Invalid cached vertex colors')
            if light_uv is not None and (light_uv.shape != (n, 2) or not np.isfinite(light_uv).all()):
                raise ValueError('Invalid cached light UVs')
            result[row['name']].append(Geometry(row['source'], positions, normals, uv, triangles, signature, bounds, colors, light_uv))
    os.utime(path, None)
    return result


def prune(directory, keep):
    files = sorted(directory.glob('*.npz'), key=lambda p: p.stat().st_mtime_ns, reverse=True)
    total = sum(p.stat().st_size for p in files)
    for path in reversed(files):
        if total <= MAX_BYTES:
            break
        size = path.stat().st_size
        if path != keep:
            path.unlink()
            total -= size
    if total > MAX_BYTES:
        keep.unlink(missing_ok=True)


def cached_candidates(game, names, bundles, directory, scan):
    from scan_bundles import bundle_paths
    paths = list(bundles) if bundles else list(bundle_paths(game, True))
    if not paths:
        return scan(game, names, bundles)
    # Prepared assets are keyed by bundle and individual mesh, not by race.
    database = directory.parent / 'assets.sqlite3'
    if database.is_file():
        try:
            from asset_database import lookup
            result, remaining = lookup(database, paths, names)
            print(f'Prepared asset database: {len(paths)-len(remaining)}/{len(paths)} bundles; '
                  f'{sum(map(len, result.values()))} candidates', flush=True)
            if remaining:
                extra, errors = scan(game, names, remaining)
                for name, meshes in extra.items():
                    result[name].extend(meshes)
                return result, errors
            return result, []
        except Exception as exc:
            print(f'Prepared database unavailable: {exc}; using original cache', flush=True)
    try:
        key = cache_key(paths, names)
        path = directory / (key + '.npz')
        if path.is_file():
            try:
                result = read_cache(path, names)
                print(f'Geometry cache hit: {sum(map(len, result.values()))} candidates', flush=True)
                return result, []
            except Exception as exc:
                print(f'Geometry cache ignored: {exc}', flush=True)
                path.unlink(missing_ok=True)
    except Exception as exc:
        print(f'Geometry cache disabled: {exc}', flush=True)
        return scan(game, names, paths)
    result, errors = scan(game, names, paths)
    # Never persist incomplete scans or data from assets changed during scanning.
    if not errors:
        try:
            if key == cache_key(paths, names):
                write_cache(path, result)
        except Exception as exc:
            print(f'Geometry cache write skipped: {exc}', flush=True)
    return result, errors
