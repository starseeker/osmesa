"""Validate the integrated private span8 path before performance timing."""
from pathlib import Path
import json
import os
import shlex
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
experiment = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
out = root / 'validation'
out.mkdir(exist_ok=True)
records = []
env = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}

def run(args, label, expected=0, cwd=repo, extra=None):
    with (out / (label + '.log')).open('w') as log:
        result = subprocess.run(list(map(str, args)), cwd=cwd, env=env | (extra or {}),
                                stdout=log, stderr=subprocess.STDOUT)
    records.append(dict(label=label, command=list(map(str, args)), cwd=str(cwd),
                        environment=extra or {}, exit=result.returncode, expected=expected))
    (out / 'records.json').write_text(json.dumps(records, indent=2) + '\n')
    print(label, result.returncode, flush=True)
    if result.returncode != expected:
        raise SystemExit('Unexpected result: ' + label)

for mode in ('guarded', 'mixed', 'unconditional', 'pressure', 'pow', 'pressure-pow'):
    run([root / 'candidate/examples/span8_test', mode], 'span8-' + mode)

# Mutate generated interpolation, compile just the affected JIT object,
# and link the unchanged validator with that object. The production and
# timed candidate allocations/executables remain untouched.
negative = out / 'negative'
negative.mkdir(exist_ok=True)
source = (root / 'candidate-source/src/shader/prog_kernel_x64.dasc').read_text()
assert 'vaddss xmm2, xmm0, xmm1' in source
(negative / 'mutant.dasc').write_text(source.replace('vaddss xmm2, xmm0, xmm1',
                                                     'vsubss xmm2, xmm0, xmm1', 1))
run([root / 'candidate/osmesa_minilua', 'dynasm/dynasm.lua', '-o',
     negative / 'prog_kernel_x64.h', negative / 'mutant.dasc'], 'generate-mutant',
    cwd=root / 'candidate-source/src/shader')
commands = subprocess.check_output(['ninja', '-t', 'commands', 'span8_test'],
                                    cwd=root / 'candidate', text=True).splitlines()
compile_command = next(shlex.split(x) for x in commands if 'span8_test.dir' in x and
                       '/prog_kernel_jit.c' in x and ' -c ' in x)
old_object = compile_command[compile_command.index('-o') + 1]
compile_command[1:1] = ['-I' + str(negative)]
compile_command[compile_command.index('-o') + 1] = str(negative / 'jit.o')
run(compile_command, 'compile-mutant', cwd=root / 'candidate')
link = shlex.split(next(x for x in commands if ' -o examples/span8_test ' in x))
while link[0] in (':', '&&'):
    link.pop(0)
if '&&' in link:
    link = link[:link.index('&&')]
assert old_object in link
link[link.index(old_object)] = str(negative / 'jit.o')
link[link.index('-o') + 1] = str(negative / 'span8_test')
run(link, 'link-mutant', cwd=root / 'candidate')
run([negative / 'span8_test'], 'reject-mutant', expected=1)

run(['cmake', '-S', root / 'candidate-source', '-B', root / 'asan', '-G', 'Ninja',
     '-DCMAKE_BUILD_TYPE=RelWithDebInfo', '-DOSMESA_ENABLE_SHADER_JIT=ON',
     '-DOSMESA_BUILD_EXAMPLES=ON',
     '-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -ffp-contract=off'],
    'configure-asan')
run(['cmake', '--build', root / 'asan', '--target', 'span8_test', '-j', '4'], 'build-asan')
for mode in ('guarded', 'pressure-pow'):
    run([root / 'asan/examples/span8_test', mode], 'asan-' + mode)

# Actual application images and a perspective workload are checked with
# the pristine parent, candidate-off and candidate-on. These are untimed
# validation runs, regardless of any consumer timing fields in their logs.
for mode in ('normal', 'face', 'pass'):
    images = []
    for variant, enabled in (('parent', '0'), ('candidate', '0'), ('candidate', '1')):
        prefix = out / ('image-' + mode + '-' + variant + '-' + enabled)
        run([root / 'perspective_bench', '--mode', mode, '--grid', '1',
             '--width', '512', '--height', '384', '--frames', '1', '--warmup', '1',
             '--varying-normals'], prefix.name,
            extra=dict(LD_LIBRARY_PATH=str(root / variant / 'src'),
                       OSMESA_EXPERIMENT_SPAN8=enabled, OSMESA_RASTER_QUEUE='0',
                       OSMESA_RASTER_WORKERS='0', OSMESA_BENCH_IMAGE=str(prefix.with_suffix('.rgba'))))
        images.append(prefix.with_suffix('.rgba').read_bytes())
    assert images[0] == images[1] == images[2], mode
print('PASS span8 validation, generated interpolation mutant, sanitizers and perspective images')
