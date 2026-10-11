"""Build isolated capture/replay tools with a C compiler and vendored minilua."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys

experiment = Path(__file__).resolve().parent
repo = experiment.parents[1]
out = Path(sys.argv[1]).resolve()
out.mkdir(parents=True, exist_ok=True)
commands = []

def run(args, label, cwd=repo):
    with (out / (label + '.log')).open('w') as log:
        result = subprocess.run([str(x) for x in args], cwd=cwd, stdout=log, stderr=subprocess.STDOUT)
    commands.append(dict(command=[str(x) for x in args], cwd=str(cwd), exit=result.returncode))
    (out / 'build.json').write_text(json.dumps(commands, indent=2) + '\n')
    print(label, 'exit', result.returncode, flush=True)
    if result.returncode:
        raise SystemExit(result.returncode)

run([sys.executable, experiment / 'prepare.py', out], 'prepare')
run(['cmake', '-S', out / 'capture-source', '-B', out / 'capture-build', '-G', 'Ninja',
     '-DOSMESA_ENABLE_SHADER_JIT=ON', '-DOSMESA_BUILD_EXAMPLES=OFF',
     '-DCMAKE_BUILD_TYPE=RelWithDebInfo'], 'configure-capture')
run(['cmake', '--build', out / 'capture-build', '-j', '4'], 'build-capture')
run([out / 'capture-build/osmesa_minilua', 'dynasm/dynasm.lua', '-o', out / 'wide.h',
     out / 'wide.dasc'], 'generate-wide', repo / 'src/shader')
includes = [repo / 'include', repo / 'src', repo / 'src/main', repo / 'src/glapi',
            repo / 'src/shader', out / 'capture-build/shader-generated', out]
common = [os.environ.get('CC', 'cc'), '-O2', '-g', '-ffp-contract=off', '-DPTHREADS',
          '-DUSE_MGL_NAMESPACE'] + ['-I' + str(p) for p in includes]
run(common + ['-DOSMESA_ENABLE_SHADER_JIT', experiment / 'arithmetic.c',
              repo / 'src/shader/prog_kernel.c', repo / 'src/glapi/glthread.c',
              '-lm', '-pthread', '-o', out / 'arithmetic'], 'build-arithmetic')
run(common + [experiment / 'tiles.c', repo / 'src/swrast/s_geometry.c',
              repo / 'src/swrast/s_shorttri.c', '-lm', '-o', out / 'tiles'], 'build-tiles')
(out / 'experiment-sources.json').write_text(json.dumps({
    str(p.relative_to(repo)): hashlib.sha256(p.read_bytes()).hexdigest()
    for p in sorted(experiment.iterdir()) if p.is_file()
}, indent=2) + '\n')
