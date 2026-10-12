"""Independently reconstruct production span8 evidence from frozen raw runs."""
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
assert sha(root / 'prepared.json') == freeze['prepared_sha256']
assert sha(root / 'source.tar') == freeze['source_archive_sha256']
with tarfile.open(root / 'source.tar') as archive:
    for name, digest in freeze['sources'].items():
        assert sha(repo / name) == digest, name
        assert hashlib.sha256(archive.extractfile(name).read()).hexdigest() == digest, name
for name, digest in freeze['experiment'].items():
    assert sha(repo / 'experiments/span8_integration' / name) == digest, name
assert sha(repo / 'experiments/span8/observe.py') == freeze['observer_sha256']
for variant, digest in freeze['libraries'].items():
    assert sha(root / variant / 'src/libosmesa.so') == digest
for name, digest in freeze['artifacts'].items():
    assert sha(root / name) == digest, name
for variant, count in (('candidate',285), ('nojit',192), ('clang',33), ('asan',33)):
    log = (root / (variant + '-tests.log')).read_text()
    assert f'100% tests passed, 0 tests failed out of {count}' in log
    assert 'ERROR: AddressSanitizer' not in log and 'runtime error:' not in log
mutants = read(root / 'mutant-validation/records.json')
assert len(mutants) == 4 and all(r['exit'] == r['expected'] for r in mutants)
assert 'span8 mismatch' in (root / 'mutant-validation/reject-mutant.log').read_text()
references = {}
obol = read(root / 'obol-validation/records.json')
assert len(obol) == 24
for record in obol:
    assert record['exit'] == 0
    prefix = root / 'obol-validation' / record['prefix']
    images = [Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)]
    assert record['images'] == [hashlib.sha256(x).hexdigest() for x in images]
    case = json.dumps(record['case'], sort_keys=True)
    if case not in references: references[case] = images
    assert images == references[case]
    if record['case']['workers']: assert 'worker_threads=3' in prefix.with_suffix('.log').read_text()
proof = read(root / 'execution-proof/records.json')
assert proof['exit'] == 0 and proof['kernel']['minimum_span'] == 16
assert proof['library_sha256'] == freeze['libraries']['candidate']
assert proof['script_sha256'] == sha(repo / 'experiments/span8_integration/proof.py')
assert proof['kernel']['scratch_vectors'] == 318
assert 'AUTOMATIC_WIDE_FRAME ' in (root / 'execution-proof/observe.log').read_text()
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
assert any(r['directory'].startswith('measured-fragments-') for r in audited)
assert any(r['directory'].startswith('measured-cad-') for r in audited)

def exports(path):
    return sorted(line.split()[-1] for line in subprocess.check_output(['nm', '-D', '--defined-only', str(path)], text=True).splitlines())
def needed(path):
    return re.findall(r'\(NEEDED\).*\[(.*?)\]', subprocess.check_output(['readelf', '-d', str(path)], text=True))
parent, candidate = [root / v / 'src/libosmesa.so' for v in ('parent', 'candidate')]
assert exports(parent) == exports(candidate) and len(exports(candidate)) == 1007
assert needed(parent) == needed(candidate)
main = read(root / 'main-image/records.json')
main_library = repo / '.build/src/libosmesa.so'
assert main['exit'] == 0 and sha(main_library) == main['library_sha256']
assert exports(main_library) == exports(candidate) and needed(main_library) == needed(candidate)
assert '100% tests passed, 0 tests failed out of 2' in (root / 'main-tests.log').read_text()
reference = next(r for r in obol if r['variant'] == 'parent' and
                 r['case']['model'] == 'temple' and r['case']['instances'] == 2)
assert main['images'] == reference['images']
for i, digest in enumerate(main['images']):
    p = root / 'main-image' / f'temple-{i}.ppm'
    assert sha(p) == digest
    assert p.read_bytes() == (root / 'obol-validation' / (reference['prefix'] + f'-{i}.ppm')).read_bytes()
report = dict(freeze_sha256=sha(root / 'freeze.json'), commit=freeze['commit'], series=audited,
    validation=dict(gcc=285, nojit=192, clang=33, asan_ubsan=33, obol_executions=24, obol_images=144,
                    actual_automatic_kernel=proof['kernel']),
    exports=len(exports(candidate)), needed=needed(candidate), libraries=freeze['libraries'],
    auditor_sha256=sha(Path(__file__)), main_library_sha256=main['library_sha256'],
    main_validation_sha256=sha(root / 'main-image/records.json'))
(root / 'audit.json').write_text(json.dumps(report, indent=2) + '\n')
print('PASS frozen production inputs, validators, actual dispatch, raw metrics, complete images and paired quiet-core medians')
for row in audited: print(row['directory'], row['runs'], 'runs,', row['quiet_runs'], 'quiet')
