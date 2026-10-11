"""Untimed real Obol image comparisons, including queued draw snapshots."""
from pathlib import Path
import hashlib
import itertools
import json
import os
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
out = root / 'obol-validation'
out.mkdir(exist_ok=True)
cases = [dict(model=m, normals=n, instances=16, size=512, workers=0)
         for m, n in itertools.product(('parkbench', 'temple'), ('authored', 'face'))]
cases += [dict(model=m, normals='authored', instances=2,
               size=512 if m == 'parkbench' else 1024, workers=0) for m in ('parkbench', 'temple')]
cases += [dict(model='parkbench', normals=n, instances=16, size=512, workers=3)
          for n in ('authored', 'face')]
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
records = []
for index, case in enumerate(cases):
    reference = None
    for variant, enabled in (('parent', '0'), ('candidate', '0'), ('candidate', '1')):
        prefix = out / f'{index}-{variant}-{enabled}'
        args = [str(repo / '.build-glsl-final-assessment/obol_cad_bench'), '--route', 'glsl',
                '--normals', case['normals'], '--updates', 'material', '--views', 'orbit',
                '--instances', str(case['instances']), '--scene',
                '/home/cyapp/starseeker/obol/examples/Mentor/data/' + case['model'] + '.iv',
                '--size', str(case['size']), '--frames', '2', '--warmup', '1', '--output', str(prefix)]
        extra = dict(LD_LIBRARY_PATH=str(root / variant / 'src'), OSMESA_EXPERIMENT_SPAN8=enabled,
                     OSMESA_RASTER_WORKERS=str(case['workers'] + 1 if case['workers'] else 0),
                     OSMESA_RASTER_QUEUE='1' if case['workers'] else '0', OSMESA_BENCH_PIN_THREADS='0')
        with prefix.with_suffix('.log').open('w') as log:
            p = subprocess.run(args, env=base | extra, stdout=log, stderr=subprocess.STDOUT)
        records.append(dict(case=case, variant=variant, enabled=enabled, command=args,
                            environment=extra, exit=p.returncode, prefix=prefix.name))
        (out / 'records.json').write_text(json.dumps(records, indent=2) + '\n')
        assert p.returncode == 0, prefix
        log = prefix.with_suffix('.log').read_text()
        if case['workers']:
            assert 'worker_threads=3' in log
        images = [Path(str(prefix) + f'-{i}.ppm').read_bytes() for i in range(6)]
        records[-1]['images'] = [hashlib.sha256(image).hexdigest() for image in images]
        if reference is None:
            reference = images
        assert images == reference, prefix
        (out / 'records.json').write_text(json.dumps(records, indent=2) + '\n')
    print('PASS Obol images', case, flush=True)
print('PASS', len(records), 'untimed Obol executions and', 6 * len(records), 'complete saved images')
