#!/usr/bin/env python3
"""Al Dente 0.0.1: read-only Unity bundle and static-batch inventory.

Scans each bundle independently, including extensionless files. Optionally
matches serialized mesh metadata against a runtime recovery report.
No assets are extracted, rewritten or installed by this diagnostic.
"""
from __future__ import annotations

import argparse
from collections import Counter
import gc
import json
from pathlib import Path
import sys

SIGNATURES = (b"UnityFS\0", b"UnityRaw\0", b"UnityWeb\0")


def bundle_paths(game: Path, scan_all: bool):
    """Prioritize scene bundles, then models and shared resources."""
    data = [p for p in game.glob("*_Data") if (p / "Managed").is_dir()]
    if len(data) != 1:
        raise ValueError(f"Expected one Unity data directory; found {len(data)}")
    root = data[0] / "StreamingAssets" / "Windows"
    preferred = [root / "scene" / f"scene_environment{i}" for i in range(1, 5)]
    preferred += [root / f"environment{i}" for i in range(1, 5)]
    preferred += [root / "common" / "common"]
    paths = preferred + (sorted(data[0].rglob("*")) if scan_all else [])
    seen = set()
    for path in paths:
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        with path.open("rb") as stream:
            if stream.read(16).startswith(SIGNATURES):
                yield path


def read_targets(path: Path | None):
    if path is None:
        return Counter()
    report = json.loads(path.read_text(encoding="utf-8"))
    return Counter(
        (row["mesh"], row["vertices"], tuple(tuple(s) for s in row["submeshes"]))
        for row in report["objects"] if row["status"] == "batch"
    )


def mesh_signature(mesh):
    # Vertex count is stored in VertexData for this generation of Unity.
    data = getattr(mesh, "m_VertexData", None)
    count = getattr(data, "m_VertexCount", None)
    submeshes = tuple((int(s.topology), int(s.indexCount)) for s in mesh.m_SubMeshes)
    return (mesh.m_Name, int(count) if count is not None else None, submeshes)


def scan(path, targets, unitypy):
    result = dict(meshes=0, combined=0, matches=[], candidates=[], errors=[])
    try:
        env = unitypy.load(str(path))
        for obj in env.objects:
            if obj.type.name != "Mesh":
                continue
            result["meshes"] += 1
            try:
                mesh = obj.read()
                if "Combined Mesh" not in mesh.m_Name and mesh.m_Name not in {k[0] for k in targets}:
                    continue
                result["combined"] += 1
                key = mesh_signature(mesh)
                candidate = dict(name=key[0], vertices=key[1], submeshes=key[2],
                                 asset=str(obj.assets_file.name), path_id=obj.path_id)
                # Match all reported fields; unknown runtime counts are wildcards.
                matches = [t for t in targets if t[0] == key[0] and t[1] == key[1]
                           and len(t[2]) == len(key[2]) and all(
                               all(a is None or a == b for a, b in zip(expected, actual))
                               for expected, actual in zip(t[2], key[2]))]
                candidate["runtime_rows"] = sum(targets[t] for t in matches)
                result["candidates"].append(candidate)
                result["matches"].extend(matches)
            except Exception as exc:
                result["errors"].append(f"mesh {obj.path_id}: {type(exc).__name__}: {exc}")
    except Exception as exc:
        result["errors"].append(f"bundle: {type(exc).__name__}: {exc}")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("--report", type=Path, help="Existing .recovered.report.json")
    parser.add_argument("--all", action="store_true", help="Scan other bundles as well")
    parser.add_argument("--output", type=Path, default=Path("bundle-scan.json"))
    args = parser.parse_args()
    if args.report is not None and not args.report.is_file():
        parser.error(f"Report is not a file: {args.report}")
    import UnityPy
    targets = read_targets(args.report)
    paths = list(bundle_paths(args.game, args.all))
    if not paths:
        parser.error("No matching bundles found")
    print(f"Scanning {len(paths)} bundles; {len(targets)} target signatures, {sum(targets.values())} runtime rows.", flush=True)
    results = []
    matched = set()
    for path in paths:
        name = str(path.relative_to(args.game))
        print(f"Scanning {name}", flush=True)
        result = scan(path, targets, UnityPy)
        matched.update(result.pop("matches"))
        results.append(dict(file=name, **result))
        print(f"  {result['meshes']} mesh records; {result['combined']} combined candidates; "
              f"{sum(c['runtime_rows'] > 0 for c in result['candidates'])} matching candidates", flush=True)
        for error in result["errors"][:3]:
            print("  ERROR:", error, flush=True)
        gc.collect()
    summary = dict(bundles=len(results), meshes=sum(r['meshes'] for r in results),
                   combined=sum(r['combined'] for r in results),
                   bundles_with_errors=sum(bool(r['errors']) for r in results),
                   target_signatures=len(targets), matched_signatures=len(matched),
                   target_runtime_rows=sum(targets.values()), matched_runtime_rows=sum(targets[t] for t in matched))
    args.output.write_text(json.dumps(dict(summary=summary, bundles=results), indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))
    print(f"Report: {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
