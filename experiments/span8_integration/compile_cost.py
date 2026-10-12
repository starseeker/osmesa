"""Measure isolated native emission after all real-frame timing is finished."""
from pathlib import Path
import hashlib
import json
import os
import re
import shlex
import statistics
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
cpu = int(sys.argv[2])
build = root / 'candidate'
out = root / 'compile-cost'
out.mkdir(exist_ok=False)
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
freeze = json.loads((root / 'freeze.json').read_text())
assert all(sha(repo / p) == h for p, h in freeze['sources'].items())
commands = subprocess.check_output(
    ['ninja', '-C', str(build), '-t', 'commands', 'examples/native_span8_test'], text=True).splitlines()
compile_command = shlex.split(next(c for c in commands if c.endswith('/examples/native_span8_test.c')))
old_object = compile_command[compile_command.index('-o') + 1]
obj = str(out / 'compile_bench.o')
compile_command[compile_command.index('-c') + 1] = str(Path(__file__).with_name('compile_bench.c'))
for flag, value in (('-o', obj), ('-MT', obj), ('-MF', obj + '.d')):
    compile_command[compile_command.index(flag) + 1] = value
link_tokens = shlex.split(next(c for c in commands if old_object in c and ' -c ' not in c))
start = link_tokens.index(compile_command[0])
end = link_tokens.index('&&', start) if '&&' in link_tokens[start:] else len(link_tokens)
link_command = link_tokens[start:end]
link_command[link_command.index(old_object)] = obj
binary = out / 'compile_bench'
link_command[link_command.index('-o') + 1] = str(binary)
objects = {p: sha(build / p) for p in link_command if p.endswith('.o') and p != obj}
records = []
for name, command in (('compile', compile_command), ('link', link_command),
                      ('run', ['taskset', '-c', str(cpu), str(binary)])):
    with (out / (name + '.log')).open('w') as output:
        result = subprocess.run(command, cwd=build, stdout=output, stderr=subprocess.STDOUT,
            env={k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))})
    records.append(dict(stage=name, command=command, exit=result.returncode))
    (out / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
    assert result.returncode == 0, name
rows = []
for line in (out / 'run.log').read_text().splitlines():
    if not line.startswith('COMPILE '): continue
    row = dict(re.findall(r'(\w+)=([\w.]+)', line))
    rows.append({k: v if k in ('fixture', 'policy') else int(v) for k, v in row.items()})
assert len(rows) == 36
summary = []
for fixture in ('guarded', 'pressure'):
    for policy in ('off', 'auto'):
        selected = [r for r in rows if r['fixture'] == fixture and r['policy'] == policy]
        assert len(selected) == 9 and {r['rep'] for r in selected} == set(range(9))
        assert {r['iterations'] for r in selected} == {100}
        row = dict(fixture=fixture, policy=policy, batches=9, iterations=900)
        for field in ('count', 'uniforms', 'code_bytes', 'extra_vectors'):
            assert len({r[field] for r in selected}) == 1
            row[field] = selected[0][field]
        for field in ('cpu_ns', 'wall_ns'):
            values = [r[field] / r['iterations'] / 1000 for r in selected]
            row[field.replace('_ns', '_us')] = dict(median=statistics.median(values), min=min(values), max=max(values))
        summary.append(row)
assert all(sha(build / p) == h for p, h in objects.items())
report = dict(cpu=cpu, freeze_sha256=sha(root / 'freeze.json'),
    source_sha256=sha(Path(__file__).with_name('compile_bench.c')), driver_sha256=sha(Path(__file__)),
    objects=objects, binary_sha256=sha(binary), commands=records, rows=rows, summary=summary,
    scope='Synthetic immutable plans; fresh emission/link/encode/W^X publication only. IR construction, cache, destruction and rendering are outside each interval. Nine batches of 100 adjacent off/auto pairs, with alternating pair order; thread CPU and wall time include clock read overhead. No real-frame performance jobs overlap.')
(out / 'records.json').write_text(json.dumps(report, indent=2) + '\n')
for row in summary: print(row)
