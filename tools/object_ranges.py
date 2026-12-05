"""Preserve dynamic renderer slots while appending deferred mesh indices."""
from pathlib import Path


def recover_object_ranges(base, output, recovered_ranges, base_count, final_count):
    source = Path(str(base) + '.objects')
    target = Path(str(output) + '.objects')
    if not source.is_file():
        target.unlink(missing_ok=True)
        return
    fields = source.read_text(encoding='utf-8').split()
    if len(fields) < 3 or fields[0] != 'ALDOBJ01':
        raise ValueError('Invalid dynamic object manifest')
    live = Path(str(base) + '.live').read_text(encoding='utf-8').split()
    if len(live) < 2 or live[0] != 'ALDLIVE1' or fields[1] != live[1]:
        raise ValueError('Dynamic object manifest belongs to a different capture')
    count = int(fields[2])
    if not 0 <= count <= 4096 or len(fields) != 3 + count * 5:
        raise ValueError('Invalid dynamic object count')
    rows = []
    used = set()
    intervals = []
    resolved = 0
    for slot in range(1, count + 1):
        start = 3 + (slot - 1) * 5
        index, instance, first, length, player = map(int, fields[start:start + 5])
        if (index != slot or instance in used or player not in (0, 1) or
                first < 0 or length < 0 or first % 3 or length % 3 or
                first + length > base_count or (not length and first)):
            raise ValueError('Invalid dynamic object row')
        used.add(instance)
        if not length and str(instance) in recovered_ranges:
            first, length = recovered_ranges[str(instance)]
            if first < base_count or length <= 0 or first % 3 or length % 3 or first + length > final_count:
                raise ValueError('Invalid recovered object range')
            resolved += 1
        if length:
            intervals.append((first, first + length))
        rows.append(f'{slot} {instance} {first} {length} {player}')
    intervals.sort()
    if any(a[1] > b[0] for a, b in zip(intervals, intervals[1:])):
        raise ValueError('Overlapping dynamic object ranges')
    temporary = Path(str(target) + '.tmp')
    temporary.write_text('\n'.join([*fields[:3], *rows]) + '\n', encoding='utf-8')
    temporary.replace(target)
    print(f'Dynamic objects: {len(intervals)}/{count} mapped; {resolved} recovered offline')
