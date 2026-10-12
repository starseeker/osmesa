"""Reject an actual generated interpolation mutant with the unchanged test."""
from pathlib import Path
import json
import os
import shlex
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
out = root / 'mutant-validation'
out.mkdir(exist_ok=True)
records = []
env = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}

def run(args, label, expected=0, cwd=repo):
    with (out / (label + '.log')).open('w') as log:
        result = subprocess.run(list(map(str, args)), cwd=cwd, env=env,
                                stdout=log, stderr=subprocess.STDOUT)
    records.append(dict(label=label, command=list(map(str, args)), cwd=str(cwd),
                        exit=result.returncode, expected=expected))
    (out / 'records.json').write_text(json.dumps(records, indent=2) + '\n')
    assert result.returncode == expected, label
    print(label, result.returncode, flush=True)

# Mutate generated interpolation, compile just the affected JIT object,
# and link the unchanged validator with that object. The production and
# timed candidate allocations/executables remain untouched.
negative = out / 'negative'
negative.mkdir(exist_ok=True)
source = (repo / 'src/shader/prog_kernel_x64.dasc').read_text()
assert 'vaddss xmm2, xmm0, xmm1' in source
(negative / 'mutant.dasc').write_text(source.replace('vaddss xmm2, xmm0, xmm1',
                                                     'vsubss xmm2, xmm0, xmm1', 1))
run([root / 'candidate/osmesa_minilua', 'dynasm/dynasm.lua', '-o',
     negative / 'prog_kernel_x64.h', negative / 'mutant.dasc'], 'generate-mutant',
    cwd=repo / 'src/shader')
commands = subprocess.check_output(['ninja', '-t', 'commands', 'native_span8_test'],
                                    cwd=root / 'candidate', text=True).splitlines()
compile_command = next(shlex.split(x) for x in commands if 'native_span8_test.dir' in x and
                       '/prog_kernel_jit.c' in x and ' -c ' in x)
old_object = compile_command[compile_command.index('-o') + 1]
compile_command[1:1] = ['-I' + str(negative)]
compile_command[compile_command.index('-o') + 1] = str(negative / 'jit.o')
run(compile_command, 'compile-mutant', cwd=root / 'candidate')
link = shlex.split(next(x for x in commands if ' -o examples/native_span8_test ' in x))
while link[0] in (':', '&&'):
    link.pop(0)
if '&&' in link:
    link = link[:link.index('&&')]
assert old_object in link
link[link.index(old_object)] = str(negative / 'jit.o')
link[link.index('-o') + 1] = str(negative / 'native_span8_test')
run(link, 'link-mutant', cwd=root / 'candidate')
run([negative / 'native_span8_test'], 'reject-mutant', expected=1)

assert 'span8 mismatch' in (out / 'reject-mutant.log').read_text()
print('PASS generated wide interpolation mutant rejected; candidate unchanged')
