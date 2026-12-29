"""Reproduce a fixed crossover matrix. Python orchestrates the native engine only."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ('A', 'Amber', 'Fern', 'Iris', 'Elm', 'Pearl', 'Jade')
LOADS = ('none', 'Mica', 'Opal')
CARDS = ('none', 'Dusk', 'Noon')
DAMPING = {'nom': .026, 'low': .02535, 'high': .02665}


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(path, value):
    with path.open('x', encoding='utf-8') as f:
        json.dump(value, f, ensure_ascii=False, indent=2)
        f.write('\n')


def make(source, devices, swaps):
    changes = []
    for i, item in enumerate(('Dusk', 'Noon', 'Mica', 'Dusk', 'Noon', 'Opal', 'Dusk', 'Noon'), 1):
        base = [0, 0, 0, 3, 3, 0, 6, 6][i-1]
        edit = {'from': base, 'reason': '装入 ' + item, 'install': devices[item]}
        if swaps and i in (2, 5, 6, 7, 8):
            a, b = ('Dusk', 'Noon') if i <= 5 else ('Mica', 'Opal')
            edit = {'from': i - (1 if i <= 5 else 3), 'reason': f'{a} → {b}',
                    'swap': {'id': a, 'device': devices[b]}}
        changes.append(edit)
    return {'format': 'genesis.station', 'format_version': 1,
            'source': source, 'devices': [], 'changes': changes}


def status(row, slot):
    qs = [q['status'] for q in row['questions'] if q['slot'] == slot]
    if not qs:
        return ''
    return 'not_checked' if 'not_checked' in qs else 'failed' if 'failed' in qs else 'passed'


def summarize(key, row):
    name, step, damp = key
    i = row['row']
    load_id, card_id = LOADS[i//3], CARDS[i%3]
    p = row['physics']
    ev = p['evaluation']
    assert set(q['slot'] for q in row['questions']) == {load_id, card_id} - {'none'}
    assert p['status'] == 'available' or row['uses_status'] == 'not_checked'
    assert all(q['status'] == 'passed' for q in row['questions']) or row['uses_status'] != 'passed'
    return dict(source=name, step_us=step, damping=damp, row=i, load=load_id, card=card_id,
                read_from=row.get('read_from_row', ''), physics=p['status'], frames=p['sample_count'],
                goal=ev['outcome'], swing_deg=p.get('output_swing_deg',''), work_j=p.get('drive_work_j',''),
                mechanical=status(row,load_id), optical=status(row,card_id), uses=row['uses_status'],
                installation=row['installation'], initial=row['initial']['status'],
                failed='|'.join('/'.join(q) for q in row['failed']),
                unchecked='|'.join('/'.join(q) for q in row['not_checked']),
                snapshot_hash=p.get('snapshots_sha256', ''),
                diagnostic=p.get('diagnostic', ''))


def drawing(inputs, name):
    # Accept either the published example tree or a flat, frozen author handoff.
    if (inputs / 'creators').is_dir():
        return inputs / 'source-a.json' if name == 'A' else inputs / 'creators' / (name + '.json')
    return inputs / (name + '.json')


def run(case, exe, inputs, output, swaps, devices):
    name, step, damp = case
    raw = load(drawing(inputs, name))
    assert raw['step_us'] == 400 and raw['steps'] == 9750 and raw['damping_nm_s_per_rad'] == .026
    raw.update(step_us=step, steps=3900000//step, damping_nm_s_per_rad=DAMPING[damp])
    plan = make(raw, devices, swaps)
    key = f'{name}-{step}-{damp}'
    write(output / (key+'.plan.json'), plan)
    t = time.monotonic()
    cp = subprocess.run([exe, '--station', '-'], input=json.dumps(plan, ensure_ascii=False).encode(),
                        timeout=320, capture_output=True)
    if cp.returncode:
        raise RuntimeError((key, cp.stdout[:1600].decode(errors='replace'), cp.stderr[:400]))
    rec = json.loads(cp.stdout)
    write(output / (key+'.record.json'), rec)
    rows = [summarize(case, row) for row in rec['rows']]
    assert len(rows) == 9
    for i in (0, 3, 6):
        for j in (i+1, i+2):
            if rows[i]['physics'] == 'available':
                assert rows[j]['read_from'] == i
                assert rows[j]['snapshot_hash'] == rows[i]['snapshot_hash']
                assert rows[j]['mechanical'] == rows[i]['mechanical']
    print(key, rec['solve_count'], ''.join({'passed':'+','failed':'-','not_checked':'?'}[r['uses']] for r in rows),
          round(time.monotonic()-t, 2), flush=True)
    return rows


def main():
    if not __debug__:
        raise RuntimeError('enable Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', type=Path, default=ROOT / 'build/world/world_release.exe')
    parser.add_argument('--inputs', type=Path, default=ROOT / 'native/world/examples/station')
    parser.add_argument('output', type=Path)
    parser.add_argument('--sources', nargs='+', choices=SOURCES, default=SOURCES)
    parser.add_argument('--install-only', action='store_true')
    parser.add_argument('--workers', type=int, default=3)
    args = parser.parse_args()
    if len(set(args.sources)) != len(args.sources) or args.workers < 1:
        parser.error('supply unique sources and a positive worker count')
    dest = args.output
    dest.mkdir(parents=True, exist_ok=False)
    files = [args.engine, args.engine.with_name('world.dll')]
    files.extend(drawing(args.inputs, n) for n in (*args.sources, *LOADS[1:], *CARDS[1:]))
    hashes = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in files}
    write(dest/'inputs.sha256.json', hashes)
    devices = {name: load(drawing(args.inputs, name)) for name in (*LOADS[1:], *CARDS[1:])}
    jobs = [(s, step, d) for d in DAMPING for step in [400,200] for s in args.sources]
    t = time.monotonic()
    with ThreadPoolExecutor(args.workers) as pool:
        items = pool.map(lambda job:run(job, args.engine, args.inputs, dest, not args.install_only, devices), jobs)
        records = [r for group in items for r in group]
    with (dest/'results.csv').open('x', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    print('rows', len(records), 'solves', sum(r['read_from']=='' for r in records),
          'wall_seconds', round(time.monotonic()-t, 2))


if __name__ == '__main__':
    main()
