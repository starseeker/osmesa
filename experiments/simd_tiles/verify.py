"""Validate replay tools and require deliberate arithmetic/order mutants to fail."""
from pathlib import Path
import json
import os
import subprocess
import sys

experiment = Path(__file__).resolve().parent
repo = experiment.parents[1]
root = Path(sys.argv[1]).resolve()
out = root / 'validation'
out.mkdir(exist_ok=True)
records = []

def run(args, label, expected=0, cwd=repo):
    with (out / (label + '.log')).open('w') as log:
        result = subprocess.run([str(x) for x in args], cwd=cwd, stdout=log, stderr=subprocess.STDOUT)
    records.append(dict(label=label, command=[str(x) for x in args], exit=result.returncode,
                        expected=expected))
    (out / 'results.json').write_text(json.dumps(records, indent=2) + '\n')
    print(label, 'exit', result.returncode, flush=True)
    if result.returncode != expected:
        raise SystemExit('Unexpected result: ' + label)

build = json.loads((root / 'build.json').read_text())
commands = {name: next(x['command'] for x in build if x['command'][-1] == str(root / name))
            for name in ('arithmetic', 'tiles')}
for name, command in commands.items():
    run(command, 'rebuild-' + name)
run([root / 'tiles', '--self-test'], 'tiles-independent')
captures = root / 'captures-frame11'
for path in sorted(captures.glob('*.geometry')):
    run([root / 'tiles', path, 'tile8', '1'], 'tiles-' + path.stem)
for path in sorted(captures.glob('*.kernel-*')):
    if path.suffix == '.log':
        continue
    run([root / 'arithmetic', path, '--validate'], 'arithmetic-' + path.name)

negative = out / 'negative'
negative.mkdir(exist_ok=True)
wide = (root / 'wide.dasc').read_text()
assert 'vmulps ' in wide
(negative / 'wide.dasc').write_text(wide.replace('vmulps ', 'vaddps ', 1))
run([root / 'capture-build/osmesa_minilua', 'dynasm/dynasm.lua', '-o', negative / 'wide.h',
     negative / 'wide.dasc'], 'generate-arithmetic-mutant', cwd=repo / 'src/shader')
command = commands['arithmetic'][:]
command.insert(1, '-I' + str(negative))
command[-1] = str(negative / 'arithmetic')
run(command, 'build-arithmetic-mutant')
kernel = captures / 'parkbench-authored-16-512.kernel-0'
run([negative / 'arithmetic', kernel, '--validate'], 'reject-arithmetic-mutant', expected=1)

source = (experiment / 'tiles.c').read_text()
marker = '    for (tile = 0; tile < columns * rows; ++tile) {\n        const unsigned x0'
assert source.count(marker) == 1
reverse = '''    /* Deliberate mutant: reverse only each bin's primitive order. */
    for (tile = 0; tile < columns * rows; ++tile) {
        unsigned a = work->starts[tile], b = work->cursor[tile];
        while (a + 1 < b) {
            unsigned tmp = work->references[a];
            work->references[a++] = work->references[--b];
            work->references[b] = tmp;
        }
    }
'''
(negative / 'tiles.c').write_text(source.replace(marker, reverse + marker))
command = commands['tiles'][:]
command.insert(1, '-I' + str(experiment))
command[command.index(str(experiment / 'tiles.c'))] = str(negative / 'tiles.c')
command[-1] = str(negative / 'tiles')
run(command, 'build-order-mutant')
run([negative / 'tiles', captures / 'parkbench-authored-16-512.geometry', 'tile8', '1'],
    'reject-order-mutant', expected=1)

# Native-generated instructions cannot be instrumented, but every new C
# capture/replay allocation, adapter, bin and encoder operation can be.
for name, original in commands.items():
    command = original[:]
    command[1:1] = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    command[-1] = str(out / (name + '-sanitized'))
    run(command, 'build-sanitized-' + name)
run([out / 'tiles-sanitized', '--self-test'], 'sanitized-tiles-independent')
for name in ('parkbench-authored-16-512', 'temple-authored-2-1024'):
    run([out / 'tiles-sanitized', captures / (name + '.geometry'), 'tile8', '1'],
        'sanitized-tiles-' + name)
for name in ('parkbench-authored-16-512', 'parkbench-face-16-512'):
    run([out / 'arithmetic-sanitized', captures / (name + '.kernel-0'), '--validate'],
        'sanitized-arithmetic-' + name)
print('PASS replay validation, sanitizer checks and deliberate negative controls.')
