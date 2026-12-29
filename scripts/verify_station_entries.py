"""Compare three ways to count the same passages on nine assemblies.

The six documents each contain 27 rows. Only the native engine measures
motion, visibility and fixed-clock timing. Output goes to a fresh directory.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from itertools import product
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def build(examples, step, damping):
    def get(name):
        return load(examples / 'creators' / (name + '.json'))

    def drive(sketch):
        return dict(sketch, step_us=step, steps=3900000 // step, damping_nm_s_per_rad=damping)

    changes = [{'from': 0, 'reason': '换输入孔位', 'source': drive(get('Jade-99'))}]
    for limit, name, reason in ((2, 'Mica-S7', '改七齿梳尺'), (4, 'Blue-print', '改印刷位置')):
        changes.extend({'from': i, 'reason': reason, 'replace': get(name)} for i in range(limit))
    changes.append({'from': 0, 'reason': '加入原始 A 参照',
                    'source': drive(load(examples / 'source-a.json'))})
    for name, reason in (('Blue-entry', '把短扫也纳入核对'), ('Blue-complete', '只计完整进出')):
        changes.extend({'from': i, 'reason': reason, 'install': get(name)} for i in range(9))
    return dict(format='genesis.station', format_version=1, source=drive(get('Jade')),
                devices=[get('Mica'), get('Blue'), get('Blue-clock')], changes=changes)


def compare(rows, i, step, damping):
    before, after, complete = rows[i], rows[i+9], rows[i+18]
    assert len(before['questions']) == 9
    for row in (after, complete):
        assert row['physics'] == before['physics'] and row['questions'][:9] == before['questions']
        assert row['read_from_row'] == (8 if i == 8 else i % 4)
        assert row['installation'] == before['installation']
    result = dict(combo=i, step_us=step, damping=damping, from_row=i, row=i+9, complete_row=i+18,
                  complete_only=complete['uses_status'], original=before['uses_status'],
                  with_entry=after['uses_status'], installation=after['installation'])
    for k, side in enumerate(('L', 'R')):
        a, b, c = before['questions'][7+k], after['questions'][9+k], complete['questions'][9+k]
        assert a['mode'] == 'each_visit' and b['mode'] == c['mode'] == 'each_entry'
        assert a['id'] == b['id'] == c['id'] == 'Mica-' + side
        assert b['boundary'] == 'observed' and c['boundary'] == 'complete'
        assert c['edge_entries_us'] == b['edge_entries_us']
        assert c['visit_count'] + len(c['edge_entries_us']) == b['visit_count']
        result.update({side + '_complete': c['visit_count'],
                       side + '_complete_unqualified': c['unqualified_entries'],
                       side + '_edges_us': str(c['edge_entries_us']),
                       side + '_complete_status': c['status'],
                       side + '_qualified': a['visit_count'], side + '_entries': b['visit_count'],
                       side + '_unqualified': b['unqualified_entries'],
                       side + '_first_unqualified_us': str(b.get('first_unqualified_entry_us', '')),
                       side + '_worst_us': b['shortest_best_window_us'], side + '_status': b['status']})
    return result


def check(args, step, damping):
    doc = build(args.examples, step, damping)
    key = f'{step}-{damping}'
    plan = args.output / f'{key}.plan.json'
    dest = args.output / f'{key}.record.json'
    with plan.open('x', encoding='utf-8') as f:
        json.dump(doc, f, ensure_ascii=False, indent=2)
        f.write('\n')
    p = subprocess.run([args.engine, '--station', plan, '--out', dest], capture_output=True, timeout=360)
    if p.returncode:
        raise RuntimeError((key, p.stdout[:500], p.stderr[:400]))
    report = load(dest)
    assert report['plan'] == doc and report['solve_count'] == 5 and len(report['rows']) == 27
    return [compare(report['rows'], i, step, damping) for i in range(9)]


def main():
    if not __debug__:
        raise RuntimeError('enable Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--engine', type=Path, default=ROOT / 'build/world/world_release.exe')
    parser.add_argument('--examples', type=Path, default=ROOT / 'native/world/examples/station')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    jobs = product([400, 200], [.026, .02535, .02665])
    with ThreadPoolExecutor(3) as pool:
        results = [row for batch in pool.map(lambda job: check(args, *job), jobs) for row in batch]
    with (args.output / 'results.csv').open('x', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=results[0].keys())
        writer.writeheader()
        writer.writerows(results)
    for key in ('original', 'with_entry', 'complete_only'):
        print(key, sum(row[key] == 'passed' for row in results), '/', len(results))


if __name__ == '__main__':
    main()
