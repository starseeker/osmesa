"""Observe one automatic wide entry inside an actual Obol frame window.

GDB reads kernel metadata and sets an entry breakpoint only after the loop
begins. This run is diagnostic; none of its timings are performance data.
"""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
out = root / 'execution-proof'
out.mkdir(exist_ok=True)
library = root / 'candidate/src/libosmesa.so'
consumer = repo / '.build-glsl-final-assessment/obol_cad_bench'
script = r'''set pagination off
set confirm off
set breakpoint pending on
set startup-with-shell off
set args --route glsl --normals authored --updates material --views orbit --instances 2 --scene /home/cyapp/starseeker/obol/examples/Mentor/data/temple.iv --size 1024 --frames 1 --warmup 1
start
python
import gdb,json
entries={}
breakpoints=[]
assert sorted({x.filename for x in gdb.objfiles() if x.filename.endswith('/libosmesa.so')})==EXPECTED_LIBRARIES
class Publish(gdb.Breakpoint):
 def stop(self):
  k=gdb.parse_and_eval('k')
  if int(k['native_span8']):
   entries[int(k['native_span8'])]=dict(count=int(k['count']),uniforms=int(k['uniform_count']),scratch_vectors=int(k['native_span8_scratch']),minimum_span=int(k['native_span8_min']),code_bytes=int(k['native_size']))
  return False
class Wide(gdb.Breakpoint):
 def __init__(self,address,metadata):
  super().__init__('*'+hex(address),internal=False)
  self.metadata=metadata
 def stop(self):
  print('AUTOMATIC_WIDE_FRAME '+json.dumps(self.metadata))
  for b in breakpoints: b.enabled=False
  return False
class Window(gdb.Breakpoint):
 def stop(self):
  fmt=gdb.parse_and_eval('(char*)$rsi').string()
  if fmt.startswith('BENCH_WINDOW begin_ns='):
   libraries=sorted({x.filename for x in gdb.objfiles() if x.filename.endswith('/libosmesa.so')})
   assert libraries==EXPECTED_LIBRARIES,libraries
   for address,metadata in entries.items(): breakpoints.append(Wide(address,metadata))
  return False
publisher=Publish(PUBLISH_SITE,internal=False)
window=Window('__printf_chk',internal=False)
end
continue
'''
# Observe publication directly: the compiler is tail-called on this build,
# so a debugger finish breakpoint may select an artificial caller frame.
source = repo / 'src/shader/prog_kernel_jit.c'
line = source.read_text().splitlines().index('    a->code = NULL;') + 1
script = script.replace('EXPECTED_LIBRARIES', repr([str(library)]))
script = script.replace('PUBLISH_SITE', repr(str(source) + ':' + str(line)))
(out / 'observe.gdb').write_text(script)
env = {k: v for k, v in os.environ.items() if not k.startswith(('OSMESA_', 'OBOL_CAD_'))}
extra = dict(LD_LIBRARY_PATH=str(library.parent), OSMESA_RASTER_QUEUE='0', OSMESA_RASTER_WORKERS='0')
env.update(extra)
command = ['gdb', '-q', '-batch', '-x', str(out / 'observe.gdb'), str(consumer)]
with (out / 'observe.log').open('w') as log:
    result = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT)
log = (out / 'observe.log').read_text()
rows = [json.loads(line.split(' ', 1)[1]) for line in log.splitlines()
        if line.startswith('AUTOMATIC_WIDE_FRAME ')]
assert result.returncode == 0 and len(rows) == 1 and 'exited normally]' in log
assert rows[0]['minimum_span'] == 16 and rows[0]['scratch_vectors'] > 0
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
(out / 'records.json').write_text(json.dumps(dict(command=command, exit=result.returncode,
    environment=extra, kernel=rows[0], library_sha256=sha(library), consumer_sha256=sha(consumer),
    script_sha256=sha(Path(__file__)), scope='One actual automatic call after frame-window begin; all diagnostic timings excluded'), indent=2) + '\n')
print('PASS actual automatic wide execution inside an Obol frame', rows[0])
