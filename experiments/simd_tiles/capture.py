"""Collect untimed real Obol input traces after initialization and audits."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
out = root / 'captures-frame11'
out.mkdir(exist_ok=True)
consumer = Path(os.environ.get('OSMESA_PROTOTYPE_CONSUMER',
    str(repo / '.build-glsl-final-assessment/obol_cad_bench'))).resolve()
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
base.update(LD_LIBRARY_PATH=str(root / 'capture-build/src'), OSMESA_RASTER_WORKERS='0',
            OSMESA_RASTER_QUEUE='0', OSMESA_BENCH_PIN_THREADS='0')
records = []
cases = [('parkbench', 'authored', 16, 512), ('temple', 'authored', 16, 512),
         ('parkbench', 'face', 16, 512), ('temple', 'face', 16, 512),
         ('parkbench', 'authored', 2, 512), ('temple', 'authored', 2, 1024)]
for model, normals, instances, size in cases:
    name = f'{model}-{normals}-{instances}-{size}'
    prefix = out / name
    env = base | dict(OSMESA_PROTOTYPE_CAPTURE=str(prefix), OSMESA_PROTOTYPE_FRAME='11')
    cmd = [str(consumer), '--route', 'glsl', '--normals', normals, '--updates', 'material',
           '--views', 'orbit', '--instances', str(instances), '--scene',
           '/home/cyapp/starseeker/obol/examples/Mentor/data/' + model + '.iv',
           '--size', str(size), '--frames', '1', '--warmup', '1', '--output', str(prefix)]
    with prefix.with_suffix('.log').open('w') as log:
        result = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT)
    files = [prefix.with_suffix('.geometry'), *sorted(out.glob(name + '.kernel-*'))]
    assert files[0].stat().st_size > 16, 'Capture must contain submitted geometry'
    assert len(files) > 1, 'Capture must contain an actually selected fragment kernel'
    record = dict(name=name, command=cmd, exit=result.returncode,
                  renderer_sha256=hashlib.sha256((root / 'capture-build/src/libosmesa.so').read_bytes()).hexdigest(),
                  scope='Untimed frame 11 capture. Consumer checks real images; replay has a separate coverage/order contract.',
                  files={p.name: dict(bytes=p.stat().st_size,
                                     sha256=hashlib.sha256(p.read_bytes()).hexdigest()) for p in files})
    records.append(record)
    (root / 'captures-frame11.json').write_text(json.dumps(records, indent=2) + '\n')
    print(name, 'exit', result.returncode, 'triangles', (files[0].stat().st_size - 16) // 56,
          'kernels', len(files) - 1, flush=True)
    if result.returncode:
        raise SystemExit(result.returncode)
