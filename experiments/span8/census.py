"""Build a separate counted renderer and prove actual consumer span8 use."""
from pathlib import Path
import hashlib
import itertools
import json
import os
import re
import shutil
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
experiment = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
source = root / 'census-source'
out = root / 'census'
out.mkdir(exist_ok=True)
records = []
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}

def run(args, label, extra=None):
    with (out / (label + '.log')).open('w') as log:
        p = subprocess.run(list(map(str, args)), cwd=repo, env=base | (extra or {}),
                           stdout=log, stderr=subprocess.STDOUT)
    records.append(dict(label=label, command=list(map(str, args)), environment=extra or {}, exit=p.returncode))
    (out / 'records.json').write_text(json.dumps(records, indent=2) + '\n')
    print(label, p.returncode, flush=True)
    if p.returncode:
        raise SystemExit(p.returncode)
    return (out / (label + '.log')).read_text()

assert not source.exists(), 'Use a fresh census source directory'
shutil.copytree(root / 'candidate-source', source)
p = source / 'src/shader/prog_execute.c'
text = 'extern void prototype_span8_count(unsigned width);\n' + p.read_text()
counts = {'8': 0, '4': 0, 'tail': 0}
def counted(match):
    suffix = match[1]
    width = '8' if suffix == '8' else 'packet.lanes' if suffix else '4'
    counts['tail' if suffix == '_tail' else width] += 1
    return '(prototype_span8_count(' + width + '), ' + match[0][:-1] + ');'
text = re.sub(r'k->native_span(8|_tail)?\([^;]+\);', counted, text)
assert counts == {'8': 1, '4': 2, 'tail': 1}, counts
p.write_text(text)
p = source / 'CMakeLists.txt'
p.write_text(p.read_text() + '\ntarget_sources(osmesa PRIVATE "' + str(experiment / 'census.c') + '")\n')
run(['cmake', '-S', source, '-B', root / 'census-build', '-G', 'Ninja',
     '-DCMAKE_BUILD_TYPE=RelWithDebInfo', '-DOSMESA_ENABLE_SHADER_JIT=ON',
     '-DOSMESA_BUILD_EXAMPLES=OFF'], 'configure')
run(['cmake', '--build', root / 'census-build', '--target', 'osmesa', '-j', '4'], 'build')
env = dict(LD_LIBRARY_PATH=str(root / 'census-build/src'), OSMESA_EXPERIMENT_SPAN8='1',
           OSMESA_RASTER_WORKERS='0', OSMESA_RASTER_QUEUE='0', OSMESA_BENCH_PIN_THREADS='0')
rows = []
for model, normals in itertools.product(('parkbench', 'temple'), ('authored', 'face')):
    prefix = out / (model + '-' + normals)
    args = [repo / '.build-glsl-final-assessment/obol_cad_bench', '--route', 'glsl',
            '--normals', normals, '--updates', 'material', '--views', 'orbit',
            '--instances', '16', '--scene', '/home/cyapp/starseeker/obol/examples/Mentor/data/' + model + '.iv',
            '--size', '512', '--frames', '2', '--warmup', '1', '--output', prefix]
    log = run(args, prefix.name, env)
    census = json.loads(re.search(r'^SPAN8_CENSUS (\{.*\})$', log, re.M)[1])
    assert census['calls']['8'] > 0
    rows.append(dict(case=prefix.name, census=census))
for mode, grid in itertools.product(('normal', 'face'), (1, 32)):
    name = mode + '-grid' + str(grid)
    log = run([root / 'perspective_bench', '--mode', mode, '--grid', str(grid),
               '--frames', '2', '--warmup', '1', '--varying-normals'], name, env)
    census = json.loads(re.search(r'^SPAN8_CENSUS (\{.*\})$', log, re.M)[1])
    assert census['calls']['8'] > 0
    rows.append(dict(case=name, census=census))
(out / 'summary.json').write_text(json.dumps(dict(rows=rows,
    library_sha256=hashlib.sha256((root / 'census-build/src/libosmesa.so').read_bytes()).hexdigest(),
    scope='Untimed diagnostic renderer only. Counts include startup/audits/warmup. No speedup is inferred from these runs.'), indent=2) + '\n')
print('PASS actual eight-lane consumer execution; diagnostic timings excluded')
