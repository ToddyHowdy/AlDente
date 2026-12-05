#!/usr/bin/env python3
"""Prepare a persistent, indexed mesh library from locally installed assets.

Each bundle is committed independently. Recovery reads only the names requested
by the current capture, with the original matcher deciding which asset fits.
No live transforms, material IDs or game files are stored or modified.
"""
from __future__ import annotations

import argparse
import gc
import hashlib
from importlib.metadata import version
import io
import json
import os
from pathlib import Path
import sqlite3
import sys
import time

import numpy as np

SCHEMA = 1


def default_database():
    return Path(os.getenv('XDG_CACHE_HOME', str(Path.home() / '.cache'))) / 'aldente/assets.sqlite3'


def decoder_key():
    import recover
    from geometry_cache import __file__ as cache_source
    h = hashlib.sha256()
    for path in (Path(recover.__file__), Path(cache_source), Path(__file__)):
        h.update(path.read_bytes())
    return f'{SCHEMA}:{version("UnityPy")}:{h.hexdigest()}'


def fingerprint(path):
    stat = path.stat()
    return f'{stat.st_size}:{stat.st_mtime_ns}'


def connect(path, writable=False):
    if writable:
        path.parent.mkdir(parents=True, exist_ok=True)
        db = sqlite3.connect(path, timeout=30)
        db.execute('PRAGMA foreign_keys=ON')
        db.execute('PRAGMA journal_mode=WAL')
        db.executescript('''
            CREATE TABLE IF NOT EXISTS bundles (
                path TEXT PRIMARY KEY, stamp TEXT NOT NULL, decoder TEXT NOT NULL,
                count INTEGER NOT NULL, error TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS meshes (
                bundle TEXT NOT NULL REFERENCES bundles(path) ON DELETE CASCADE,
                name TEXT NOT NULL, source TEXT NOT NULL, payload BLOB,
                error TEXT NOT NULL, PRIMARY KEY(bundle,source));
            CREATE INDEX IF NOT EXISTS mesh_name ON meshes(bundle, name);
        ''')
    else:
        db = sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True, timeout=5)
    return db


def encode(mesh):
    arrays = {field: getattr(mesh, field) for field in
              ('positions', 'normals', 'uv', 'bounds', 'vertex_colors', 'light_uv')
              if getattr(mesh, field) is not None}
    arrays['signature'] = np.asarray(mesh.signature, dtype=np.int64).reshape(-1, 2)
    arrays.update({f't{i}': part for i, part in enumerate(mesh.triangles)})
    stream = io.BytesIO()
    # Uncompressed arrays avoid CPU decompression at race load time.
    np.savez(stream, **arrays)
    return stream.getvalue()


def decode(payload, source):
    from recover import Geometry
    with np.load(io.BytesIO(payload), allow_pickle=False) as data:
        signature = tuple(tuple(int(x) for x in row) for row in data['signature'])
        positions, normals, uv, bounds = [data[k] for k in ('positions', 'normals', 'uv', 'bounds')]
        n = len(positions)
        if positions.shape != (n, 3) or normals.shape != (n, 3) or uv.shape != (n, 2) or bounds.shape != (6,):
            raise ValueError('Invalid mesh dimensions')
        colors = data['vertex_colors'] if 'vertex_colors' in data else None
        light = data['light_uv'] if 'light_uv' in data else None
        if (colors is not None and colors.shape != (n, 3)) or (light is not None and light.shape != (n, 2)):
            raise ValueError('Invalid optional vertex channel')
        if not all(np.isfinite(a).all() for a in (positions, normals, uv, bounds, colors, light) if a is not None):
            raise ValueError('Invalid vertex values')
        triangles = [data[f't{i}'] for i in range(len(signature))]
        for part in triangles:
            if part.ndim != 2 or part.shape[1] != 3 or part.dtype.kind != 'u' or (part.size and part.max() >= n):
                raise ValueError('Invalid triangle indices')
        return Geometry(source, positions, normals, uv, triangles, signature, bounds, colors, light)


def bundle_rows(path):
    """Yield independently decoded assets; record named failures for fallback."""
    import UnityPy
    from UnityPy.helpers.MeshHelper import MeshHandler
    from recover import decode_geometry
    env = UnityPy.load(str(path))
    for obj in env.objects:
        if obj.type.name != 'Mesh':
            continue
        source = f'{path}:{obj.assets_file.name}:{obj.path_id}'
        # If metadata cannot be read, we cannot prove which name failed.
        mesh = obj.read()
        try:
            payload = encode(decode_geometry(mesh, source, MeshHandler))
            yield mesh.m_Name, source, payload, ''
        except Exception as exc:
            yield mesh.m_Name, source, None, f'{type(exc).__name__}: {exc}'


def valid(row, stamp, key):
    return row is not None and row[0] == stamp and row[1] == key and not row[2]


def prepare(game, database, force=False, paths=None, reader=bundle_rows):
    from scan_bundles import bundle_paths
    paths = list(paths) if paths is not None else list(bundle_paths(game, True))
    if not paths:
        raise ValueError('No Unity bundles found')
    key = decoder_key()
    db = connect(database, True)
    started = time.monotonic()
    failures = 0
    try:
        for i, path in enumerate(paths, 1):
            name = str(path.resolve())
            stamp = fingerprint(path)
            row = db.execute('SELECT stamp, decoder, error FROM bundles WHERE path=?', (name,)).fetchone()
            if not force and valid(row, stamp, key):
                print(f'[{i}/{len(paths)}] Cached {path.name}', flush=True)
                continue
            print(f'[{i}/{len(paths)}] Preparing {path.name}', flush=True)
            try:
                # A crash or cancellation rolls back this bundle, not earlier work.
                with db:
                    db.execute('DELETE FROM bundles WHERE path=?', (name,))
                    db.execute('INSERT INTO bundles VALUES(?,?,?,?,?)', (name, stamp, key, 0, ''))
                    count = errors = 0
                    for mesh_name, source, payload, error in reader(path):
                        db.execute('INSERT INTO meshes VALUES(?,?,?,?,?)', (name, mesh_name, source, payload, error))
                        count += payload is not None
                        errors += bool(error)
                    if fingerprint(path) != stamp:
                        raise ValueError('Bundle changed while preparing')
                    db.execute('UPDATE bundles SET count=? WHERE path=?', (count, name))
                print(f'  {count} meshes prepared; {errors} named failures', flush=True)
            except Exception as exc:
                failures += 1
                with db:
                    db.execute('DELETE FROM bundles WHERE path=?', (name,))
                    db.execute('INSERT INTO bundles VALUES(?,?,?,?,?)', (name, stamp, key, 0, str(exc)))
                print(f'  Bundle failed: {exc}', flush=True)
            finally:
                gc.collect()
        db.execute('PRAGMA wal_checkpoint(TRUNCATE)')
    finally:
        db.close()
    print(f'Preparation complete in {time.monotonic()-started:.1f}s; {failures} bundle failures.', flush=True)
    return failures


def lookup(database, paths, names):
    """Return cached candidates and a list of bundles requiring live fallback."""
    result = {name: [] for name in names}
    fallback = []
    key = decoder_key()
    db = connect(database)
    try:
        db.execute('BEGIN')  # Read a consistent view during concurrent preparation.
        for path in paths:
            path_name = str(path.resolve())
            row = db.execute('SELECT stamp, decoder, error FROM bundles WHERE path=?', (path_name,)).fetchone()
            if not valid(row, fingerprint(path), key):
                fallback.append(path)
                continue
            local = []
            failed = False
            wanted = sorted(names)
            # Bound SQL variables on older SQLite builds.
            for start in range(0, len(wanted), 400):
                batch = wanted[start:start + 400]
                placeholders = ','.join('?' for _ in batch)
                rows = db.execute(f'SELECT name, source, payload, error FROM meshes WHERE bundle=? AND name IN ({placeholders})', (path_name, *batch))
                for name, source, payload, error in rows:
                    if error or payload is None:
                        failed = True
                        break
                    try:
                        local.append((name, decode(payload, source)))
                    except Exception:
                        failed = True
                        break
                if failed:
                    break
            if failed or fingerprint(path) != row[0]:
                fallback.append(path)
            else:
                for name, mesh in local:
                    result[name].append(mesh)
    finally:
        db.close()
    return result, fallback


def status(game, database):
    from scan_bundles import bundle_paths
    paths = list(bundle_paths(game, True))
    result = dict(bundles=len(paths), ready=0, meshes=0, bytes=0, failed_meshes=0)
    if not database.is_file():
        return result
    result['bytes'] = sum(p.stat().st_size for p in (database, Path(str(database)+'-wal')) if p.exists())
    key = decoder_key()
    db = connect(database)
    try:
        db.execute('BEGIN')  # Read a consistent view during concurrent preparation.
        for path in paths:
            name = str(path.resolve())
            row = db.execute('SELECT stamp, decoder, error, count FROM bundles WHERE path=?', (name,)).fetchone()
            if valid(row, fingerprint(path), key):
                result['ready'] += 1
                result['meshes'] += row[3]
                result['failed_meshes'] += db.execute('SELECT count(*) FROM meshes WHERE bundle=? AND error<>\'\'', (name,)).fetchone()[0]
    finally:
        db.close()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    parser.add_argument('--database', type=Path, default=default_database())
    parser.add_argument('--status', action='store_true')
    parser.add_argument('--force', action='store_true')
    args = parser.parse_args()
    try:
        if args.status:
            print(json.dumps(status(args.game, args.database)))
            return 0
        return int(bool(prepare(args.game, args.database, args.force)))
    except (OSError, ValueError, sqlite3.Error, ImportError) as exc:
        print(f'Asset database: {exc}', file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == '__main__':
    sys.exit(main())
