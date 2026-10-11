"""Reconstruct retained replay timing and qualification from raw observations.

This checks the local evidence, not complete application performance. It
does not rerun or modify benchmark executables, captures or raw records.
"""
from pathlib import Path
import hashlib
import io
import json
import re
import statistics
import subprocess
import sys
import tarfile

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
read = lambda p: json.loads(p.read_text())
freezes = {}
for name in ('measurement-freeze.json', 'measurement-freeze-cpu4.json'):
    freeze = read(root / name)
    archive = subprocess.check_output(['git', 'archive', freeze['commit']], cwd=repo)
    with tarfile.open(fileobj=io.BytesIO(archive), mode='r:') as tree:
        for path, digest in freeze['sources'].items():
            assert hashlib.sha256(tree.extractfile(path).read()).hexdigest() == digest, path
    for path, digest in freeze['binaries'].items():
        assert sha(root / path) == digest, path
    freezes[freeze['commit']] = freeze

captures = {}
for capture in read(root / 'captures-frame11.json'):
    assert capture['exit'] == 0
    assert sha(root / 'capture-build/src/libosmesa.so') == capture['renderer_sha256']
    for name, record in capture['files'].items():
        path = root / 'captures-frame11' / name
        assert path.stat().st_size == record['bytes'] and sha(path) == record['sha256']
        captures[name] = record['sha256']
for record in read(root / 'build.json'):
    assert record['exit'] == 0
validation = read(root / 'validation/results.json')
for record in validation:
    assert record['exit'] == record['expected']
    log = (root / 'validation' / (record['label'] + '.log')).read_text()
    if record['label'].startswith('sanitized-'):
        assert 'ERROR: AddressSanitizer' not in log and 'runtime error:' not in log
    if record['label'].startswith('arithmetic-'):
        assert 'VALIDATED 65536 output components' in log
    if record['label'].startswith('tiles-') and record['label'] != 'tiles-independent':
        assert 'ordered framebuffer bytes match at tile sizes 4/8/16' in log
assert 'VALIDATED 12288 independent per-triangle' in (root / 'validation/tiles-independent.log').read_text()
for label in ('reject-arithmetic-mutant', 'reject-order-mutant'):
    assert next(x for x in validation if x['label'] == label)['exit'] == 1

audited = []
for directory in sorted(root.glob('measured-*')):
    metadata = read(directory / 'metadata.json')
    records = read(directory / 'runs.json')
    freeze = freezes[metadata['current_commit']]
    series = metadata['series']
    binary = 'arithmetic' if series == 'arithmetic' else 'tiles'
    assert metadata['binary_sha256'] == freeze['binaries'][binary]
    for name, digest in metadata['experiment_sources'].items():
        assert digest == freeze['sources']['experiments/simd_tiles/' + name]
    for name, digest in metadata['captures'].items():
        assert digest == captures[name]
    cpu, sibling = metadata.get('replay_cpu', 5), metadata.get('sibling_cpu', 11)
    assert len(records) == len(metadata['cases']) * len(metadata['variants']) * metadata['repetitions']
    seen = set()
    for record in records:
        key = (record['rep'], json.dumps(record['case'], sort_keys=True), record['variant'])
        assert key not in seen
        seen.add(key)
        prefix = directory / record['prefix']
        assert read(prefix.with_suffix('.exit.json'))['returncode'] == 0
        log = prefix.with_suffix('.log').read_text()
        result = json.loads(next(x for x in reversed(log.splitlines()) if x.startswith('{')))
        assert result == record['result']
        window = re.findall(r'^BENCH_WINDOW (begin|end)_ns=(\d+) cpu=(\d+)$', log, re.M)
        assert [x[0] for x in window] == ['begin', 'end']
        assert all(int(x[2]) == cpu for x in window)
        start, end = [int(x[1]) for x in window]
        assert start < end
        metric = metadata['metric']
        measured = (end - start) / result['iterations']
        measured /= record['case']['active'] if series == 'arithmetic' else 1e6
        assert abs(measured - result[metric]) <= .000000501
        samples = read(prefix.with_suffix('.cpu.json'))
        assert all(a['t_ns'] < b['t_ns'] for a, b in zip(samples, samples[1:]))
        inside = [s for s in samples if start <= s['t_ns'] <= end]
        before = [s for s in samples if s['t_ns'] <= start]
        after = [s for s in samples if s['t_ns'] >= end]
        for sample in inside:
            assert list(sample['affinity'].values()) == [str(cpu)] and sample['pinned']
            assert sample['executable'] == str(root / binary)
        activity = read(prefix.with_suffix('.activity.json'))
        assert activity == record['activity']
        assert activity['benchmark_window_ns'] == [start, end]
        assert activity['observed_inside_samples'] == len(inside)
        quiet = False
        if len(inside) >= 2 and before and after and before[-1]['pinned'] and after[0]['pinned']:
            first, last = before[-1], after[0]
            own = last['own_ticks'] - first['own_ticks']
            busy = {}
            for index in (cpu, sibling):
                name = 'cpu' + str(index)
                delta = [b - a for a, b in zip(first['cpus'][name], last['cpus'][name])]
                external = sum(delta[i] for i in (0, 1, 2, 5, 6, 7)) - (own if index == cpu else 0)
                busy[name] = max(0, external) / sum(delta) if sum(delta) else None
            assert activity['sibling_busy'] == busy and activity['own_ticks'] == own
            assert activity['observed_window_ns'] == [first['t_ns'], last['t_ns']]
            quiet = all(x is not None and x <= .15 for x in busy.values())
        assert activity['quiet'] == quiet
    reconstructed = []
    baseline = metadata['variants'][0]
    for case in metadata['cases']:
        comparisons = {}
        for variant in metadata['variants'][1:]:
            pairs = []
            for rep in range(metadata['repetitions']):
                a, b = [next(x for x in records if x['case'] == case and
                             x['rep'] == rep and x['variant'] == v) for v in (baseline, variant)]
                if series == 'tiles':
                    assert a['result']['pixels'] == b['result']['pixels']
                    assert a['result']['image_hash'] == b['result']['image_hash']
                elif case['gather']:
                    assert a['result']['checksum'] == b['result']['checksum']
                pairs.append(dict(rep=rep, qualified=a['activity']['quiet'] and b['activity']['quiet'],
                                  speedup=a['result'][metric] / b['result'][metric]))
            good = [x['speedup'] for x in pairs if x['qualified']]
            comparisons[variant] = dict(pairs=pairs, qualified_pairs=len(good),
                                        median_speedup=statistics.median(good) if good else None,
                                        all_run_median_speedup=statistics.median(x['speedup'] for x in pairs))
        reconstructed.append(dict(case=case, comparisons=comparisons))
    assert reconstructed == read(directory / 'summary.json')
    audited.append(dict(directory=directory.name, runs=len(records),
                        quiet_runs=sum(x['activity']['quiet'] for x in records),
                        metadata_sha256=sha(directory / 'metadata.json'),
                        runs_sha256=sha(directory / 'runs.json'),
                        summary_sha256=sha(directory / 'summary.json')))
assert not subprocess.check_output(['git', 'diff', 'ad37049', '--', 'src', 'include', 'CMakeLists.txt'], cwd=repo)
production = repo / '.build/src/libosmesa.so'
assert sha(production) == 'e4bbe044e9df970077af444e823c50a9690173a577bbf7220c124b1902859486'
(root / 'audit.json').write_text(json.dumps(dict(series=audited, validations=len(validation),
                                              production_sha256=sha(production)), indent=2) + '\n')
print('PASS raw timing, activity decisions, paired medians, frozen inputs, validation and unchanged production renderer')
for series in audited:
    print(series['directory'], series['runs'], 'runs,', series['quiet_runs'], 'quiet')
