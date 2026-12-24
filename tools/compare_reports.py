"""Compare two saved Profiler reports (JSON): before and after a change to a mod."""
from pathlib import Path
import argparse
import json
import sys


def load(path):
    report = json.loads(Path(path).read_text(encoding='utf-8'))
    if report.get('schema') != 2:
        raise ValueError(f'{path} is not a report of MT2 Profiler 0.2.0 or later')
    return report


def costs(report):
    rows = {}
    for mod in report['mods']:
        rows[(mod['id'], '')] = mod['ms_per_frame']
        for section in mod['sections']:
            rows[(mod['id'], section['name'])] = section['ms_per_frame']
    return rows


def compare(before, after):
    first, last = costs(before), costs(after)
    lines = ['| Value | Before | After | Change |', '|---|---:|---:|---:|']
    for label, read in (('FPS', lambda r: r['fps']), ('Slowest 1 percent FPS', lambda r: r['fps_low_1_percent']),
                        ('Frame ms', lambda r: r['frame_ms']['average']), ('All mods ms per frame', lambda r: r['mods_ms'])):
        lines.append(f'| {label} | {read(before):.2f} | {read(after):.2f} | {read(after) - read(before):+.2f} |')
    lines += ['', '| Mod | Where | Before ms | After ms | Change ms |', '|---|---|---:|---:|---:|']
    for key in sorted(first.keys() | last.keys(), key=lambda key: (key[0], -abs(last.get(key, 0) - first.get(key, 0)))):
        old, new = first.get(key), last.get(key)
        cells = ['-' if value is None else f'{value:.3f}' for value in (old, new)]
        lines.append(f'| {key[0]} | {key[1] or "total"} | {cells[0]} | {cells[1]} | {(new or 0) - (old or 0):+.3f} |')
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before')
    parser.add_argument('after')
    args = parser.parse_args()
    try:
        print(compare(load(args.before), load(args.after)), end='')
    except (OSError, ValueError, KeyError) as error:
        print(f'error: {type(error).__name__}: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
