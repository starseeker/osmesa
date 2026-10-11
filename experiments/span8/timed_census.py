"""Read diagnostic counters at actual consumer loop boundaries under GDB.

No benchmark or renderer is rebuilt or changed. These runs are untimed
diagnostics: debugger-disturbed frame timings are never performance data.
"""
from pathlib import Path
import hashlib
import itertools
import json
import os
import re
import shlex
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
out = root / 'timed-census'
out.mkdir(exist_ok=True)
library = root / 'census-build/src/libosmesa.so'
cases = [dict(model=m, normals=n, instances=16, size=512)
         for m, n in itertools.product(('parkbench', 'temple'), ('authored', 'face'))]
cases += [dict(model=m, normals='authored', instances=2, size=512 if m == 'parkbench' else 1024)
          for m in ('parkbench', 'temple')]
base = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
base.update(LD_LIBRARY_PATH=str(library.parent), OSMESA_EXPERIMENT_SPAN8='1',
            OSMESA_RASTER_QUEUE='0', OSMESA_RASTER_WORKERS='0', OSMESA_BENCH_PIN_THREADS='0')
rows = []
for index, case in enumerate(cases):
    prefix = out / str(index)
    args = ['--route', 'glsl', '--normals', case['normals'], '--updates', 'material',
            '--views', 'orbit', '--instances', str(case['instances']), '--scene',
            '/home/cyapp/starseeker/obol/examples/Mentor/data/' + case['model'] + '.iv',
            '--size', str(case['size']), '--frames', '6', '--warmup', '1', '--output', str(prefix)]
    script = '''set pagination off
set confirm off
set breakpoint pending on
python
import gdb,json
class Window(gdb.Breakpoint):
    before = None
    def stop(self):
        # The frozen consumer's fortified printf has its format in RSI.
        fmt = gdb.parse_and_eval('(char*)$rsi').string()
        if fmt.startswith('BENCH_WINDOW '):
            value = gdb.parse_and_eval("'census.c'::calls")
            counts = [int(value[i]) for i in range(9)]
            if fmt.startswith('BENCH_WINDOW begin_ns='):
                libraries = sorted({x.filename for x in gdb.objfiles() if x.filename.endswith('/libosmesa.so')})
                assert libraries == EXPECTED_LIBRARIES, libraries
                self.before = counts
            elif fmt.startswith('BENCH_WINDOW end_ns='):
                assert self.before is not None
                print('TIMED_CENSUS ' + json.dumps({str(i): counts[i]-self.before[i] for i in (1,2,3,4,8)}))
        return False
Window('__printf_chk', internal=True)
end
run ARGUMENTS
'''.replace('EXPECTED_LIBRARIES', repr([str(library)])).replace('ARGUMENTS', shlex.join(args))
    prefix.with_suffix('.gdb').write_text(script)
    command = ['gdb', '-q', '-batch', '-x', str(prefix.with_suffix('.gdb')),
               str(repo / '.build-glsl-final-assessment/obol_cad_bench')]
    with prefix.with_suffix('.log').open('w') as log:
        result = subprocess.run(command, env=base, stdout=log, stderr=subprocess.STDOUT)
    log = prefix.with_suffix('.log').read_text()
    match = re.findall(r'^TIMED_CENSUS (\{.*\})$', log, re.M)
    assert result.returncode == 0 and len(match) == 1, prefix
    counts = json.loads(match[0])
    rows.append(dict(case=case, command=command, exit=result.returncode, frames=6,
                     counts=counts, prefix=prefix.name,
                     images=[hashlib.sha256(Path(str(prefix) + f'-{i}.ppm').read_bytes()).hexdigest() for i in range(6)]))
    (out / 'records.json').write_text(json.dumps(rows, indent=2) + '\n')
    print('COUNT', case, counts, flush=True)
(out / 'metadata.json').write_text(json.dumps(dict(
    library_sha256=hashlib.sha256(library.read_bytes()).hexdigest(),
    consumer_sha256=hashlib.sha256((repo / '.build-glsl-final-assessment/obol_cad_bench').read_bytes()).hexdigest(),
    script_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
    scope='Diagnostic native fused call differences over six actual timed frames, excluding startup/audits/warmup. All debugger-disturbed timings are excluded.'), indent=2) + '\n')
print('PASS actual frame-window packet counts; no diagnostic timing accepted')
