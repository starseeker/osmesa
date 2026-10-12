"""Pin production source, validation and timing inputs without overwriting."""
from pathlib import Path
import hashlib
import io
import json
import subprocess
import sys
import tarfile

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
assert not (root / 'freeze.json').exists(), 'Use a fresh evidence directory'
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip()
assert not subprocess.check_output(['git', 'diff', 'HEAD', '--', 'src', 'include', 'cmake', 'examples', 'CMakeLists.txt'], cwd=repo)
subprocess.run(['git', 'archive', '--format=tar', '-o', str(root / 'source.tar'), commit], cwd=repo, check=True)
paths = subprocess.check_output(['git', 'ls-files', '-z'], cwd=repo).decode().split('\0')
sources = {p: sha(repo / p) for p in paths
           if p.startswith(('src/', 'include/', 'cmake/', 'examples/')) or p == 'CMakeLists.txt'}
old = json.loads((repo / '.build-fused-span8-evidence/freeze.json').read_text())
assert sha(root / 'parent/src/libosmesa.so') == old['libraries']['parent']
baseline = subprocess.check_output(['git', 'archive', 'e69f867'], cwd=repo)
with tarfile.open(fileobj=io.BytesIO(baseline)) as archive:
    for name, digest in old['source_trees']['parent'].items():
        if name.startswith(('src/', 'include/', 'cmake/')) or name == 'CMakeLists.txt':
            assert hashlib.sha256(archive.extractfile(name).read()).hexdigest() == digest, name
prepared = dict(baseline_commit=old['baseline_commit'], parent_library_sha256=old['libraries']['parent'],
                baseline_manifest_sha256=sha(repo / '.build-fused-span8-evidence/freeze.json'),
                note='Frozen pristine four-lane renderer; core sources match pre-integration e69f867')
(root / 'prepared.json').write_text(json.dumps(prepared, indent=2) + '\n')
artifacts = ['candidate-tests.log', 'nojit-tests.log', 'clang-tests.log', 'asan-tests.log',
             'abi.json', 'mutant-validation/records.json', 'mutant-validation/reject-mutant.log',
             'obol-validation/records.json', 'execution-proof/records.json',
             'execution-proof/observe.gdb', 'execution-proof/observe.log']
for variant in ('candidate', 'nojit', 'clang', 'asan'):
    artifacts.extend([variant + '/CMakeCache.txt', variant + '-configure.log', variant + '-build.log'])
manifest = dict(commit=commit, sources=sources, source_archive_sha256=sha(root / 'source.tar'),
    experiment={p.name: sha(p) for p in Path(__file__).parent.iterdir() if p.is_file()},
    observer_sha256=sha(repo / 'experiments/span8/observe.py'),
    libraries={v: sha(root / v / 'src/libosmesa.so') for v in ('parent', 'candidate')},
    artifacts={p: sha(root / p) for p in artifacts}, prepared_sha256=sha(root / 'prepared.json'))
with (root / 'freeze.json').open('x') as output:
    output.write(json.dumps(manifest, indent=2) + '\n')
print('Frozen production source, validation, libraries and timing tools')
