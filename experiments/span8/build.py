"""Build the private full-span experiment before any performance timing."""
from pathlib import Path
import json
import os
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
experiment = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
root.mkdir(parents=True, exist_ok=True)
records = []

def run(args, name):
    with (root / (name + '.log')).open('w') as log:
        result = subprocess.run(list(map(str, args)), cwd=repo, stdout=log, stderr=subprocess.STDOUT)
    records.append(dict(name=name, command=list(map(str, args)), exit=result.returncode))
    (root / 'build.json').write_text(json.dumps(records, indent=2) + '\n')
    print(name, result.returncode, flush=True)
    if result.returncode:
        raise SystemExit(result.returncode)

run([sys.executable, experiment / 'prepare.py', root], 'prepare')
for variant in ('parent', 'candidate'):
    run(['cmake', '-S', root / (variant + '-source'), '-B', root / variant, '-G', 'Ninja',
         '-DCMAKE_BUILD_TYPE=RelWithDebInfo', '-DOSMESA_ENABLE_SHADER_JIT=ON',
         '-DOSMESA_BUILD_EXAMPLES=ON'], 'configure-' + variant)
    run(['cmake', '--build', root / variant, '-j', '4'], 'build-' + variant)
run([os.environ.get('CC', 'cc'), '-O2', '-DUSE_MGL_NAMESPACE', '-I' + str(repo / 'include'), root / 'perspective_bench.c',
     '-L' + str(root / 'parent/src'), '-Wl,-rpath,' + str(root / 'parent/src'),
     '-losmesa', '-lm', '-o', root / 'perspective_bench'], 'build-perspective-consumer')
