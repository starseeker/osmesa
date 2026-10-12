"""Sequential real-frame comparisons: pristine parent, private off and on."""
from pathlib import Path
import hashlib
import itertools
import json
import os
import re
import statistics
import subprocess
import sys
# Share the frozen activity observer; no renderer instrumentation is used.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'span8'))
from observe import run_observed

repo = Path(__file__).resolve().parents[2]
experiment = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
series = sys.argv[2]
cpu = int(sys.argv[3]) if len(sys.argv) > 3 else 4
siblings = Path(f'/sys/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list').read_text().strip()
siblings = [int(x) for part in siblings.split(',') for x in
            (range(int(part.split('-')[0]), int(part.split('-')[1]) + 1)
             if '-' in part else [int(part)])]
assert len(siblings) == 2 and 0 not in siblings
sibling = next(x for x in siblings if x != cpu)
out = root / f'measured-{series}-cpu{cpu}'
out.mkdir(exist_ok=True)
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
read = lambda p: json.loads(p.read_text())
if series == 'cad':
    cases = [dict(model=m, normals=n, route='glsl', instances=16, size=512, frames=48, options={})
             for m, n in itertools.product(('parkbench', 'temple'), ('authored', 'face'))]
    cases += [dict(model=m, normals='authored', route='glsl', instances=2,
                   size=512 if m == 'parkbench' else 1024, frames=48, options={})
              for m in ('parkbench', 'temple')]
    cases += [dict(model=m, normals='authored', route='classic', instances=16, size=512, frames=48, options={})
              for m in ('parkbench', 'temple')]
else:
    assert series == 'fragments'
    cases = [dict(name=mode + '-perspective-' + str(grid), mode=mode, grid=grid,
                  consumer='perspective', frames=48, options={})
             for mode, grid in itertools.product(('normal', 'face'), (1, 32))]
    cases += [dict(name='normal-flat-control', mode='normal', grid=1, consumer='flat', frames=48, options={}),
              dict(name='copy-control', mode='pass', grid=32, consumer='perspective', frames=48, options={}),
              dict(name='texture-control', mode='texture', grid=1, consumer='perspective', frames=32, options={}),
              dict(name='jit-off-control', mode='normal', grid=1, consumer='perspective', frames=32,
                   options={'OSMESA_KERNEL_JIT': '0'}),
              dict(name='classic-control', mode='fixed', grid=1, consumer='perspective', frames=48, options={})]
variants = ('parent', 'off', 'on')
libraries = {v: root / ('parent' if v == 'parent' else 'candidate') / 'src/libosmesa.so' for v in variants}
consumers = dict(cad=repo / '.build-glsl-final-assessment/obol_cad_bench',
                 flat=repo / '.build-glsl-final-assessment/fragment_bench',
                 perspective=root / 'perspective_bench')
models = {m: Path('/home/cyapp/starseeker/obol/examples/Mentor/data') / (m + '.iv') for m in ('parkbench', 'temple')}
metadata = dict(series=series, cpu=cpu, sibling=sibling, observer_cpu=0, cases=cases,
                variants=list(variants), repetitions=4,
                commit=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip(),
                libraries={v: sha(p) for v, p in libraries.items()},
                consumers={v: sha(p) for v, p in consumers.items()}, models={v: sha(p) for v, p in models.items()},
                obol_library_sha256=sha(Path('/home/cyapp/starseeker/obol/build/lib/libObol.so')),
                experiment={p.name: sha(p) for p in experiment.iterdir() if p.is_file()},
                prepared_sha256=sha(root / 'prepared.json'),
                freeze_sha256=sha(root / 'freeze.json'),
                scope='Production automatic span8 versus pristine four-lane parent and disabled candidate; actual frames with quiet-core qualification.')
if (out / 'metadata.json').exists():
    assert read(out / 'metadata.json') == metadata
(out / 'metadata.json').write_text(json.dumps(metadata, indent=2) + '\n')
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
base.update(OSMESA_RASTER_WORKERS='0', OSMESA_RASTER_QUEUE='0', OSMESA_BENCH_PIN_THREADS='0')
records = read(out / 'runs.json') if (out / 'runs.json').exists() else []
references = {}
for rep in range(4):
    for index, case in enumerate(cases):
        rotation = (rep + index) % 3
        order = variants[rotation:] + variants[:rotation]
        if rep % 2:
            order = order[::-1]
        for variant in order:
            prefix = out / f'{rep}-{index}-{variant}'
            row = next((x for x in records if x['rep'] == rep and x['case'] == case and x['variant'] == variant), None)
            if row is None:
                env = base | case['options'] | dict(LD_LIBRARY_PATH=str(libraries[variant].parent),
                    OSMESA_NATIVE_SPAN8='auto' if variant == 'on' else '0')
                consumer = consumers['cad' if series == 'cad' else case['consumer']]
                args = ['taskset', '-c', str(cpu), str(consumer), '--frames', str(case['frames']), '--warmup', '3']
                if series == 'cad':
                    args += ['--route', case['route'], '--normals', case['normals'], '--updates', 'material',
                             '--views', 'orbit', '--instances', str(case['instances']), '--scene', str(models[case['model']]),
                             '--size', str(case['size']), '--output', str(prefix)]
                else:
                    args += ['--mode', case['mode'], '--grid', str(case['grid']), '--width', '1024', '--height', '768', '--varying-normals']
                    env['OSMESA_BENCH_IMAGE'] = str(prefix.with_suffix('.rgba'))
                log, activity = run_observed(args, env, prefix, cpu, sibling, libraries[variant], case['frames'], series == 'cad')
                if series == 'cad':
                    frames = [[float(v) if i in (1, 2) else int(v) for i, v in enumerate(f)] for f in re.findall(
                        r'^FRAME (\d+) wall_ms=([\d.]+) cpu_ms=([\d.]+) instructions=(\d+) caller_instructions=(\d+) worker_threads=(\d+) cycles=(\d+) cpu_before=(\d+) cpu_after=(\d+)$', log, re.M)]
                    assert len(frames) == case['frames']
                    row = dict(samples=frames)
                    for name, at in (('wall', 1), ('cpu', 2), ('instructions', 3), ('cycles', 6)):
                        row[name] = statistics.median(f[at] for f in frames)
                else:
                    values = re.findall(r'elapsed=([\d.]+).*ns_per_pixel=([\d.]+) hash=([a-f\d]+)', log)
                    assert len(values) == 1
                    row = dict(elapsed=float(values[0][0]), ns_per_pixel=float(values[0][1]), fnv=values[0][2])
                row.update(rep=rep, case=case, variant=variant, prefix=prefix.name, activity=activity)
                images = ([Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)] if series == 'cad'
                          else [prefix.with_suffix('.rgba').read_bytes()])
                row['images'] = [hashlib.sha256(x).hexdigest() for x in images]
                records.append(row)
                (out / 'runs.json').write_text(json.dumps(records, indent=2) + '\n')
            images = ([Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)] if series == 'cad'
                      else [prefix.with_suffix('.rgba').read_bytes()])
            assert row['images'] == [hashlib.sha256(x).hexdigest() for x in images]
            if index not in references:
                references[index] = images
            assert images == references[index], ('image mismatch', series, prefix.name)
        print('GROUP', series, rep, index, flush=True)
summary = []
fields = ('wall', 'cpu', 'instructions', 'cycles') if series == 'cad' else ('ns_per_pixel',)
for case in cases:
    comparisons = {}
    for a, b in (('parent', 'on'), ('off', 'on'), ('parent', 'off')):
        pairs = []
        for rep in range(4):
            first, last = [next(x for x in records if x['rep'] == rep and x['case'] == case and x['variant'] == v) for v in (a, b)]
            pairs.append(dict(rep=rep, qualified=first['activity']['quiet'] and last['activity']['quiet'],
                              reductions={k: 100 * (1 - last[k] / first[k]) if first[k] else None for k in fields}))
        good = [p for p in pairs if p['qualified']]
        comparisons[a + '-' + b] = dict(pairs=pairs, qualified_pairs=len(good),
            medians={k: statistics.median(p['reductions'][k] for p in good) if good and all(p['reductions'][k] is not None for p in good) else None for k in fields})
    summary.append(dict(case=case, comparisons=comparisons))
(out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
assert all(sha(p) == metadata['libraries'][v] for v, p in libraries.items())
assert all(sha(p) == metadata['consumers'][v] for v, p in consumers.items())
assert all(sha(experiment / p) == digest for p, digest in metadata['experiment'].items())
print('PASS', series, len(records), 'real-frame runs;', sum(x['case']['frames'] for x in records), 'frames', flush=True)
