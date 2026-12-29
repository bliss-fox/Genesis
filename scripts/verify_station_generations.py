"""Cross generations of creators' drawings, including single-device controls.

The outputs identify the row in the saved native record. The two camera edits
are locked before changing transmissions. All comparisons are made by Genesis.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from itertools import product
import json
from pathlib import Path
import subprocess

from verify_station_exchange import DAMPING, ROOT, SOURCES, load, status, write

DRIVES = ('A', 'B', 'K', *SOURCES[1:])
LOADS = ('none', 'P', 'Mica', 'Opal')
CARDS = ('none', 'T', 'Dusk', 'Noon')


def make(assets, source, step, damping):
    base = dict(assets[source], step_us=step, steps=3900000 // step,
                damping_nm_s_per_rad=DAMPING[damping])
    changes = []

    def add(parent, previous, new, reason):
        action = {'install': assets[new]} if previous == 'none' else {
            'swap': {'id': previous, 'device': assets[new]}}
        changes.append({'from': parent, 'reason': reason, **action})

    for i, device in enumerate(LOADS):
        if i:
            add(4*(i-1), LOADS[i-1], device, '装旧标靶' if i == 1 else '换挂件 ' + device)
        for j in range(1, len(CARDS)):
            add(4*i+j-1, CARDS[j-1], CARDS[j], '装旧光卡' if j == 1 else '换光卡 ' + CARDS[j])
    changes.extend([
        {'from': 8, 'reason': '两点卡', 'install': assets['Blue']},
        {'from': 16, 'reason': '固定相机', 'install': assets['Blue-clock']},
        {'from': 17, 'reason': '只调平移', 'adjust': {'id': 'Blue', 'dx_mm': .2}},
        {'from': 17, 'reason': '只改印刷', 'replace': assets['Blue-print']},
    ])
    changes.extend({'from': i, 'reason': '追加完整进入', 'install': assets['Blue-complete']}
                   for i in (17, 18, 19))
    return dict(format='genesis.station', format_version=1, source=base, devices=[], changes=changes)


def compare(args, assets, job):
    source, step, damping = job
    key = f'{source}-{step}-{damping}'
    plan = args.output / (key + '.plan.json')
    record = args.output / (key + '.record.json')
    doc = make(assets, *job)
    write(plan, doc)
    p = subprocess.run([args.engine, '--station', plan, '--out', record], capture_output=True, timeout=600)
    if p.returncode:
        raise RuntimeError((key, p.stdout[:480], p.stderr[:480]))
    report = load(record)
    rows = report['rows']
    assert report['plan'] == doc and report['solve_count'] == 4 and len(rows) == 23
    for n, row in enumerate(rows):
        first = n // 4 * 4 if n < 16 else 8
        assert row['physics']['status'] == 'available'
        assert row.get('read_from_row', n) == first and row['physics'] == rows[first]['physics']

    def fields(i):
        row = rows[i]
        return dict(source=source, step_us=step, damping=damping, row=i,
                    goal=row['physics']['evaluation']['outcome'], uses=row['uses_status'],
                    installation=row['installation'],
                    failed='|'.join('/'.join(k) for k in row['failed']),
                    unknown='|'.join('/'.join(k) for k in row['not_checked']))

    original, camera = [], []
    for i, (a, b) in enumerate(product(LOADS, CARDS)):
        row = rows[i]
        assert {q['slot'] for q in row['questions']} == {a, b} - {'none'}
        mechanical = status(rows[i // 4 * 4], a)
        assert mechanical == status(row, a)
        original.append(dict(**fields(i), load=a, card=b, bare_load=mechanical,
                             bare_card=status(rows[i % 4], b), mechanical=mechanical, optical=status(row, b),
                             swing_deg=row['physics']['output_swing_deg'], initial=row['initial']['status'],
                             read_from=row.get('read_from_row', ''),
                             snapshots_sha256=row['physics']['snapshots_sha256']))
    for i, choice in enumerate(('original', 'shift', 'print')):
        assert rows[17+i]['questions'] == rows[20+i]['questions'][:9]
        for n, policy in ((17+i, 'visits'), (20+i, 'complete')):
            row = rows[n]
            left, right = row['questions'][-2:]
            assert left['id'] == 'Mica-L' and right['id'] == 'Mica-R'
            camera.append(dict(**fields(n), choice=choice, policy=policy, mechanical=status(row, 'Mica'),
                               optical=status(row, 'Blue'), left_us=left.get('shortest_best_window_us', ''),
                               right_us=right.get('shortest_best_window_us', '')))
    print(key, 'paired passes', sum(r['uses'] == 'passed' and r['load'] != 'none' and r['card'] != 'none'
                                    for r in original), flush=True)
    return original, camera


def main():
    if not __debug__:
        raise RuntimeError('enable Python assertions')
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('output', type=Path)
    p.add_argument('--engine', type=Path, default=ROOT / 'build/world/world_release.exe')
    p.add_argument('--inputs', type=Path, default=ROOT / 'native/world/examples/station')
    p.add_argument('--workers', type=int, default=3)
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    assets = {k: load(args.inputs / ('source-' + k.lower() + '.json')) for k in ('A', 'B', 'K')}
    assets.update(P=load(args.inputs / 'target.json'), T=load(args.inputs / 'card.json'))
    for k in (*DRIVES[3:], *LOADS[2:], *CARDS[2:], 'Blue', 'Blue-clock', 'Blue-print', 'Blue-complete'):
        assets[k] = load(args.inputs / 'creators' / (k + '.json'))
    jobs = [(s, step, d) for step, d, s in product((400, 200), DAMPING, DRIVES)]
    with ThreadPoolExecutor(args.workers) as pool:
        groups = list(pool.map(lambda job: compare(args, assets, job), jobs))
    for i, name in enumerate(('results', 'transfer')):
        rows = [r for pair in groups for r in pair[i]]
        with (args.output / (name + '.csv')).open('x', encoding='utf-8-sig', newline='') as f:
            writer = csv.DictWriter(f, list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
        print(name, len(rows), sum(r['uses'] == 'passed' for r in rows))


if __name__ == '__main__':
    main()
