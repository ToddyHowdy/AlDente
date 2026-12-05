"""Summarize material assignments and missing textures without modifying captures."""
import argparse
import base64
from collections import Counter
import csv
import json
from pathlib import Path
import struct


def decoded(row, key):
    return base64.b64decode(row.get(key) or '').decode('utf-8', errors='replace')


def audit(capture):
    source = Path(str(capture) + '.materials.tsv')
    recovered = capture.with_suffix('.recovered.ald')
    sidecar = Path(str(recovered) + '.draws')
    with source.open(encoding='utf-8', newline='') as stream:
        rows = list(csv.DictReader(stream, delimiter='\t'))
    counts = Counter()
    groups = Counter()
    for row in rows:
        shader = decoded(row, 'shader_b64')
        name = decoded(row, 'material_b64')
        property_name = decoded(row, 'property_b64')
        inventory = decoded(row, 'inventory_b64')
        textured = int(row['texture']) > 0
        counts['textured' if textured else 'untextured'] += 1
        groups[shader, name, property_name, inventory, textured] += 1
    with recovered.open('rb') as stream:
        magic, version, vertices, indices = struct.unpack('<8sIII', stream.read(20))
        if magic != b'ALDENTE1' or version != 1:
            raise ValueError('Unsupported capture header')
    with sidecar.open(encoding='utf-8') as stream:
        magic = stream.readline().strip()
        if magic not in ('ALDMAT1', 'ALDMAT2', 'ALDMAT3'):
            raise ValueError('Unsupported draw file')
        folder = sidecar.parent / stream.readline().strip()
        triangles = Counter()
        missing_files = set()
        shader_triangles = Counter()
        for line in stream:
            if not line.strip():
                continue
            fields = line.split()
            first, count, texture = map(int, fields[:3])
            mode = float(fields[10])
            required = [texture]
            if mode in (-3, -5):
                required += list(map(int, fields[11:13]))
                shader_triangles['terrain'] += count // 3
                if mode == -5:
                    shader_triangles['terrain_uv'] += count // 3
            elif mode == -4:
                shader_triangles['sky'] += count // 3
            elif mode == -6:
                required += list(map(int, fields[11:13]))
                shader_triangles['water'] += count // 3
            elif mode == -7:
                shader_triangles['waterfall'] += count // 3
            if magic == 'ALDMAT3' and int(fields[21]):
                lightmap_id = int(fields[21])
                if (folder / f'{lightmap_id}.rgba').is_file():
                    shader_triangles['lightmap'] += count // 3
                else:
                    missing_files.add(lightmap_id)
            missing = {i for i in required if i and not (folder / f'{i}.rgba').is_file()}
            if not all(required):
                category = 'no_texture'
            elif missing:
                category = 'missing_texture_file'
                missing_files.update(missing)
            else:
                category = 'texture_file_present'
            triangles[category] += count // 3
        triangles['no_draw_assignment'] = indices // 3 - sum(triangles.values())
    return {
        'capture': capture.name,
        'material_rows': dict(counts),
        'triangles': dict(triangles),
        'missing_texture_ids': sorted(missing_files),
        'shader_triangles': dict(shader_triangles),
        'inventory_available': bool(rows and 'inventory_b64' in rows[0]),
        'materials': [dict(shader=shader, material=name, selected_property=prop,
                           texture_properties=inventory, textured=textured, rows=count)
                      for (shader, name, prop, inventory, textured), count in groups.most_common()],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='Original .ald capture (not recovered)')
    parser.add_argument('--output', type=Path, default=Path('material-audit.json'))
    args = parser.parse_args()
    try:
        result = audit(args.capture)
        args.output.write_text(json.dumps(result, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    except (OSError, ValueError, KeyError, struct.error) as error:
        parser.exit(1, f'Material audit: {error}\n')
    print(json.dumps({k: v for k, v in result.items() if k != 'materials'}, indent=2))
    print('Report:', args.output)


if __name__ == '__main__':
    main()
