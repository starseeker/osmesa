"""Independently audit the retained full-packet span8 experiment."""
from pathlib import Path
import hashlib
import io
import json
import re
import statistics
import subprocess
import sys
import tarfile

root = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[2]
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
read = lambda p: json.loads(p.read_text())
freeze = read(root / 'freeze.json')
prepared = read(root / 'prepared.json')
assert prepared['commit'] == freeze['baseline_commit']
archive = subprocess.check_output(['git', 'archive', prepared['commit']], cwd=repo)
with tarfile.open(fileobj=io.BytesIO(archive), mode='r:') as tree:
    for name, digest in prepared['sources'].items():
        assert hashlib.sha256(tree.extractfile(name).read()).hexdigest() == digest, name
for variant, files in freeze['source_trees'].items():
    for name, digest in files.items():
        assert sha(root / (variant + '-source') / name) == digest, (variant, name)
for name, digest in prepared['changes'].items():
    assert freeze['source_trees']['candidate'][name] == digest
for name, digest in freeze['experiment'].items():
    assert sha(repo / 'experiments/span8' / name) == digest, name
for variant, digest in freeze['libraries'].items():
    assert sha(root / variant / 'src/libosmesa.so') == digest
for name, key in (('build.json', 'build_sha256'), ('validation/records.json', 'validation_sha256'),
                  ('obol-validation/records.json', 'obol_validation_sha256'), ('ctest-candidate-off.log', 'ctest_sha256')):
    assert sha(root / name) == freeze[key]
assert all(x['exit'] == 0 for x in read(root / 'build.json'))
validation = read(root / 'validation/records.json')
for record in validation:
    assert record['exit'] == record['expected']
    log = (root / 'validation' / (record['label'] + '.log')).read_text()
    if record['label'].startswith(('span8-', 'asan-')):
        assert 'PASS 257040 span8 color/FP/uniform/plane comparisons' in log
        assert 'PASS four frozen span workers after source deletion' in log
        assert 'ERROR: AddressSanitizer' not in log and 'runtime error:' not in log
assert next(x for x in validation if x['label'] == 'reject-mutant')['exit'] == 1
assert 'span8 mismatch' in (root / 'validation/reject-mutant.log').read_text()
assert '100% tests passed, 0 tests failed out of 274' in (root / 'ctest-candidate-off.log').read_text()
references = {}
for record in read(root / 'obol-validation/records.json'):
    assert record['exit'] == 0
    prefix = root / 'obol-validation' / record['prefix']
    images = [Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)]
    assert record['images'] == [hashlib.sha256(x).hexdigest() for x in images]
    case = json.dumps(record['case'], sort_keys=True)
    if case not in references:
        references[case] = images
    assert images == references[case]
    if record['case']['workers']:
        assert 'worker_threads=3' in prefix.with_suffix('.log').read_text()
census = read(root / 'census/summary.json')
assert census['library_sha256'] == freeze['libraries']['census-build']
assert all(row['census']['calls']['8'] > 0 for row in census['rows'])
# Counter differences at the consumer boundaries distinguish actual frame
# use from startup probes. Debugger timings never enter a measured series.
diagnostic = root / 'timed-census'
diagnostic_metadata = read(diagnostic / 'metadata.json')
assert diagnostic_metadata['library_sha256'] == freeze['libraries']['census-build']
assert diagnostic_metadata['consumer_sha256'] == sha(repo / '.build-glsl-final-assessment/obol_cad_bench')
assert diagnostic_metadata['script_sha256'] == sha(repo / 'experiments/span8/timed_census.py')
diagnostic_records = read(diagnostic / 'records.json')
cad_records = read(root / 'measured-cad-cpu2/runs.json')
assert len(diagnostic_records) == 6
diagnostic_files = {}
for record in diagnostic_records:
    assert record['exit'] == 0 and record['frames'] == 6
    prefix = diagnostic / record['prefix']
    log = prefix.with_suffix('.log').read_text()
    counts = re.findall(r'^TIMED_CENSUS (\{.*\})$', log, re.M)
    assert len(counts) == 1 and json.loads(counts[0]) == record['counts']
    assert set(record['counts']) == {'1', '2', '3', '4', '8'}
    assert all(isinstance(n, int) and n >= 0 for n in record['counts'].values())
    assert 'exited normally]' in log
    assert re.findall(r'^FRAME (\d+) ', log, re.M) == [str(i) for i in range(6)]
    assert re.findall(r'^BENCH_WINDOW (begin|end)_ns=', log, re.M) == ['begin', 'end']
    reference = next(r for r in cad_records if r['variant'] == 'parent' and r['rep'] == 0
                     and r['case']['route'] == 'glsl'
                     and all(r['case'][k] == v for k, v in record['case'].items()))
    for i, digest in enumerate(record['images']):
        image = Path(str(prefix) + f'-{i}.ppm')
        assert sha(image) == digest
        expected = root / 'measured-cad-cpu2' / (reference['prefix'] + f'-{i}.ppm')
        assert image.read_bytes() == expected.read_bytes()
    assert len(record['images']) == 6
    for suffix in ('.gdb', '.log'):
        path = prefix.with_suffix(suffix)
        diagnostic_files[path.name] = sha(path)
audited = []
for directory in sorted(root.glob('measured-*')):
    metadata = read(directory / 'metadata.json')
    records = read(directory / 'runs.json')
    assert metadata['freeze_sha256'] == sha(root / 'freeze.json')
    assert metadata['prepared_sha256'] == sha(root / 'prepared.json')
    for name, digest in metadata['experiment'].items():
        assert digest == freeze['experiment'][name]
    for variant, digest in metadata['libraries'].items():
        assert digest == freeze['libraries']['parent' if variant == 'parent' else 'candidate']
    for name, digest in metadata['consumers'].items():
        p = (root / 'perspective_bench' if name == 'perspective' else
             repo / '.build-glsl-final-assessment' / ('obol_cad_bench' if name == 'cad' else 'fragment_bench'))
        assert sha(p) == digest
    for name, digest in metadata['models'].items():
        assert sha(Path('/home/cyapp/starseeker/obol/examples/Mentor/data') / (name + '.iv')) == digest
    assert sha(Path('/home/cyapp/starseeker/obol/build/lib/libObol.so')) == metadata['obol_library_sha256']
    cpu, sibling = metadata['cpu'], metadata['sibling']
    cad = metadata['series'] == 'cad'
    fields = ('wall', 'cpu', 'instructions', 'cycles') if cad else ('ns_per_pixel',)
    assert len(records) == len(metadata['cases']) * 3 * 4
    seen, references = set(), {}
    for record in records:
        key = (record['rep'], json.dumps(record['case'], sort_keys=True), record['variant'])
        assert key not in seen
        seen.add(key)
        prefix = directory / record['prefix']
        assert read(prefix.with_suffix('.exit.json'))['returncode'] == 0
        log = prefix.with_suffix('.log').read_text()
        endpoints = re.findall(r'^BENCH_WINDOW (begin|end)_ns=(\d+)(?: cpu=(\d+))?$', log, re.M)
        assert [x[0] for x in endpoints] == ['begin', 'end']
        start, end = [int(x[1]) for x in endpoints]
        assert start < end
        if cad:
            frames = [[float(v) if i in (1, 2) else int(v) for i, v in enumerate(f)] for f in re.findall(
                r'^FRAME (\d+) wall_ms=([\d.]+) cpu_ms=([\d.]+) instructions=(\d+) caller_instructions=(\d+) worker_threads=(\d+) cycles=(\d+) cpu_before=(\d+) cpu_after=(\d+)$', log, re.M)]
            assert frames == record['samples'] and len(frames) == record['case']['frames']
            assert [f[0] for f in frames] == list(range(len(frames)))
            assert all(f[5] == 0 and f[7:] == [cpu, cpu] for f in frames)
            for name, at in (('wall', 1), ('cpu', 2), ('instructions', 3), ('cycles', 6)):
                assert record[name] == statistics.median(f[at] for f in frames)
        else:
            assert all(int(x[2]) == cpu for x in endpoints)
            values = re.findall(r'elapsed=([\d.]+).*ns_per_pixel=([\d.]+) hash=([a-f\d]+)', log)
            assert len(values) == 1
            assert (float(values[0][0]), float(values[0][1]), values[0][2]) == (record['elapsed'], record['ns_per_pixel'], record['fnv'])
            estimate = record['elapsed'] * 1e9 / (1024 * 768 * record['case']['frames'])
            assert abs(estimate - record['ns_per_pixel']) < .0051
        samples = read(prefix.with_suffix('.cpu.json'))
        assert all(a['t_ns'] < b['t_ns'] for a, b in zip(samples, samples[1:]))
        inside = [s for s in samples if start <= s['t_ns'] <= end]
        before, after = [s for s in samples if s['t_ns'] <= start], [s for s in samples if s['t_ns'] >= end]
        expected_exe = (repo / '.build-glsl-final-assessment' / ('obol_cad_bench' if cad else 'fragment_bench')
                        if cad or record['case']['consumer'] == 'flat' else root / 'perspective_bench')
        for sample in inside:
            assert list(sample['affinity'].values()) == [str(cpu)] and sample['pinned']
            assert sample['executable'] == str(expected_exe)
        activity = read(prefix.with_suffix('.activity.json'))
        assert activity == record['activity'] and activity['benchmark_window_ns'] == [start, end]
        variant = 'parent' if record['variant'] == 'parent' else 'candidate'
        assert activity['mapped_renderers'] == [str(root / variant / 'src/libosmesa.so')]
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
        images = ([Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)] if cad else [prefix.with_suffix('.rgba').read_bytes()])
        assert record['images'] == [hashlib.sha256(x).hexdigest() for x in images]
        case = json.dumps(record['case'], sort_keys=True)
        if case not in references:
            references[case] = images
        assert images == references[case]
    expected = []
    for case in metadata['cases']:
        comparisons = {}
        for a, b in (('parent', 'on'), ('off', 'on'), ('parent', 'off')):
            pairs = []
            for rep in range(4):
                first, last = [next(x for x in records if x['rep'] == rep and x['case'] == case and x['variant'] == v) for v in (a, b)]
                changes = {k: 100 * (1 - last[k] / first[k]) if first[k] else None for k in fields}
                pairs.append(dict(rep=rep, qualified=first['activity']['quiet'] and last['activity']['quiet'], reductions=changes))
            good = [p for p in pairs if p['qualified']]
            comparisons[a + '-' + b] = dict(pairs=pairs, qualified_pairs=len(good), medians={
                k: statistics.median(p['reductions'][k] for p in good) if good and all(p['reductions'][k] is not None for p in good) else None for k in fields})
        expected.append(dict(case=case, comparisons=comparisons))
    assert expected == read(directory / 'summary.json')
    audited.append(dict(directory=directory.name, runs=len(records), quiet_runs=sum(x['activity']['quiet'] for x in records),
                        metadata_sha256=sha(directory / 'metadata.json'), runs_sha256=sha(directory / 'runs.json'),
                        summary_sha256=sha(directory / 'summary.json')))
assert not subprocess.check_output(['git', 'diff', freeze['baseline_commit'], '--', 'src', 'include', 'CMakeLists.txt'], cwd=repo)
assert sha(repo / '.build/src/libosmesa.so') == freeze['production_sha256']
def exports(path):
    return sorted(line.split()[-1] for line in subprocess.check_output(['nm', '-D', '--defined-only', str(path)], text=True).splitlines())
assert exports(root / 'parent/src/libosmesa.so') == exports(root / 'candidate/src/libosmesa.so')
report = dict(freeze_sha256=sha(root / 'freeze.json'), series=audited, validation_records=len(validation),
              exports=len(exports(root / 'candidate/src/libosmesa.so')), production_sha256=freeze['production_sha256'],
              auditor_sha256=sha(Path(__file__)), timed_census=dict(
                  metadata_sha256=sha(diagnostic / 'metadata.json'),
                  records_sha256=sha(diagnostic / 'records.json'), files=diagnostic_files))
(root / 'audit.json').write_text(json.dumps(report, indent=2) + '\n')
print('PASS frozen inputs, validators, images, raw frame metrics, activity, paired medians, frame-window census and unchanged production')
for row in audited:
    print(row['directory'], row['runs'], 'runs,', row['quiet_runs'], 'quiet')
