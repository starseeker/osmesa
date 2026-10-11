"""Alternating, observed replay comparisons; every noisy run is retained."""
from pathlib import Path
import hashlib
import itertools
import json
import os
import statistics
import subprocess
import sys
from observe import run_observed

experiment = Path(__file__).resolve().parent
repo = experiment.parents[1]
root = Path(sys.argv[1]).resolve()
series = sys.argv[2]
replay_cpu = int(sys.argv[3]) if len(sys.argv) > 3 else 5
observer_cpu = 0
siblings = Path(f'/sys/devices/system/cpu/cpu{replay_cpu}/topology/thread_siblings_list').read_text().strip()
siblings = [int(x) for part in siblings.split(',') for x in
            (range(int(part.split('-')[0]), int(part.split('-')[1]) + 1)
             if '-' in part else [int(part)])]
assert len(siblings) == 2 and observer_cpu not in siblings
sibling_cpu = next(x for x in siblings if x != replay_cpu)
out = root / f'measured-{series}-cpu{replay_cpu}'
out.mkdir(exist_ok=True)
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
captures = root / 'captures-frame11'
if series == 'arithmetic':
    cases = [dict(normals=normal, active=active, gather=gather,
                  iterations=4000000 if not gather else 1000000,
                  capture='parkbench-' + normal + '-16-512.kernel-0')
             for normal, active, gather in itertools.product(('authored', 'face'), (8, 4, 2, 1), (0, 1))]
    variants = ['4', '8']
    metric = 'ns_per_active'
else:
    assert series == 'tiles'
    cases = [dict(capture=name + '.geometry', iterations=iterations) for name, iterations in
             [('parkbench-authored-16-512', 128), ('temple-authored-16-512', 256),
              ('parkbench-authored-2-512', 1024), ('temple-authored-2-1024', 256)]]
    variants = ['scan', 'scan-scalar', 'tile4', 'tile8', 'tile16']
    metric = 'ms_per_replay'
binary = root / ('arithmetic' if series == 'arithmetic' else 'tiles')
metadata = dict(series=series, cases=cases, variants=variants, repetitions=4,
                replay_cpu=replay_cpu, sibling_cpu=sibling_cpu, observer_cpu=observer_cpu,
                metric=metric, binary_sha256=sha(binary),
                experiment_sources={p.name: sha(p) for p in experiment.iterdir() if p.is_file()},
                captures={c['capture']: sha(captures / c['capture']) for c in cases},
                baseline_commit=json.loads((root / 'baseline.json').read_text())['commit'],
                current_commit=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip(),
                scope='Isolated arithmetic/adapter or coverage/binning replay, not application frame speedups. Four alternating/rotated comparisons; retain all runs and qualification counts.')
if (out / 'metadata.json').exists():
    assert json.loads((out / 'metadata.json').read_text()) == metadata
(out / 'metadata.json').write_text(json.dumps(metadata, indent=2) + '\n')
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
records = json.loads((out / 'runs.json').read_text()) if (out / 'runs.json').exists() else []
for rep in range(4):
    for index, case in enumerate(cases):
        if series == 'arithmetic':
            order = variants if rep % 2 == 0 else variants[::-1]
        else:
            rotation = (rep + index) % len(variants)
            order = variants[rotation:] + variants[:rotation]
            if rep % 2:
                order = order[::-1]
        for variant in order:
            if any(x['rep'] == rep and x['case'] == case and x['variant'] == variant for x in records):
                continue
            prefix = out / f'{rep}-{index}-{variant}'
            args = ['taskset', '-c', str(replay_cpu), str(binary), str(captures / case['capture'])]
            args += ([variant, str(case['active']), str(case['gather']), str(case['iterations'])]
                     if series == 'arithmetic' else [variant, str(case['iterations'])])
            result, activity = run_observed(args, base, prefix, replay_cpu, sibling_cpu, observer_cpu)
            records.append(dict(rep=rep, case=case, variant=variant, result=result,
                                activity=activity, prefix=prefix.name))
            (out / 'runs.json').write_text(json.dumps(records, indent=2) + '\n')
        print('GROUP', series, rep, index, flush=True)
summary = []
baseline = variants[0]
for case in cases:
    comparisons = {}
    for variant in variants[1:]:
        pairs = []
        for rep in range(4):
            a = next(x for x in records if x['case'] == case and x['rep'] == rep and x['variant'] == baseline)
            b = next(x for x in records if x['case'] == case and x['rep'] == rep and x['variant'] == variant)
            pairs.append(dict(rep=rep, qualified=a['activity']['quiet'] and b['activity']['quiet'],
                              speedup=a['result'][metric] / b['result'][metric]))
            if series == 'tiles':
                assert a['result']['image_hash'] == b['result']['image_hash']
                assert a['result']['pixels'] == b['result']['pixels']
            elif case['gather']:
                assert a['result']['checksum'] == b['result']['checksum']
        good = [x['speedup'] for x in pairs if x['qualified']]
        comparisons[variant] = dict(pairs=pairs, qualified_pairs=len(good),
                                    median_speedup=statistics.median(good) if good else None,
                                    all_run_median_speedup=statistics.median(x['speedup'] for x in pairs))
    summary.append(dict(case=case, comparisons=comparisons))
(out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
assert sha(binary) == metadata['binary_sha256']
assert all(sha(experiment / name) == digest for name, digest in metadata['experiment_sources'].items())
assert all(sha(captures / name) == digest for name, digest in metadata['captures'].items())
print('PASS', series, len(records), 'complete replay executions', flush=True)
