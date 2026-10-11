"""Pin completed private builds and validation before starting comparisons.

Use a fresh evidence directory. Never replace an accepted input manifest;
post-timing diagnostics and reports can be added without changing it.
"""
from pathlib import Path
import hashlib
import json
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
root = Path(sys.argv[1]).resolve()
destination = root / 'freeze.json'
assert not destination.exists(), 'An existing freeze must not be replaced'
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
prepared = json.loads((root / 'prepared.json').read_text())
sources = {}
for variant in ('parent', 'candidate', 'census'):
    directory = root / (variant + '-source')
    assert directory.is_dir(), directory
    sources[variant] = {str(p.relative_to(directory)): sha(p)
                        for p in directory.rglob('*') if p.is_file()}
assert sources['parent'] == prepared['sources']
for name, digest in prepared['changes'].items():
    assert sources['candidate'][name] == digest, name
record = dict(
    commit=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip(),
    baseline_commit=prepared['commit'], source_trees=sources,
    experiment={p.name: sha(p) for p in Path(__file__).parent.iterdir() if p.is_file()},
    libraries={v: sha(root / v / 'src/libosmesa.so')
               for v in ('parent', 'candidate', 'census-build')},
    production_sha256=sha(repo / '.build/src/libosmesa.so'),
    build_sha256=sha(root / 'build.json'),
    validation_sha256=sha(root / 'validation/records.json'),
    obol_validation_sha256=sha(root / 'obol-validation/records.json'),
    ctest_sha256=sha(root / 'ctest-candidate-off.log'))
with destination.open('x') as output:
    output.write(json.dumps(record, indent=2) + '\n')
print('Frozen private sources, libraries, validation and experiment inputs')
