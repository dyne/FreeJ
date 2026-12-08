"""A rejected embedded descriptor without producer metadata remains installable."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

build, driver = (Path(arg).resolve() for arg in sys.argv[1:])
env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
evidence = build/'tests/edit-inventory-unknown-evidence'
evidence.mkdir(parents=True, exist_ok=True)
result = subprocess.run([driver], env=env, capture_output=True, timeout=30)
(evidence/'runtime.stdout').write_bytes(result.stdout)
(evidence/'runtime.stderr').write_bytes(result.stderr)
assert result.returncode == 0, (result.returncode, result.stderr)
cap = json.loads(result.stdout)
assert cap['effects'] == []
assert not cap['frei0r_inventory']['bundle']['producer_catalog_present']
row, = cap['frei0r_inventory']['plugins']
assert row['canonical_id'] == 'xfade0r' and not row['registered']
assert row['metadata_source'] == 'unavailable' and row['metadata_unavailable_reason']
for key in ['display_name', 'author', 'explanation', 'color_model', 'frei0r_version', 'plugin_version',
            'default_geometry', 'parameter_count', 'arity']:
    assert key in row and row[key] is None, (key, row)
assert not row['parameters_known'] and row['parameters'] == []
assert row['kind'] == 'unknown' and not row['geometry']['verified']
assert all(not operation['supported'] for operation in row['operations'].values())
print('PASS failed init with no producer retains complete explicit unknown metadata and geometry', flush=True)
with tempfile.TemporaryDirectory(prefix='unknown-', dir=evidence) as temporary:
    root = Path(temporary)
    run = subprocess.run(['cmake', '--install', build, '--prefix', root/'installed'], env=env, capture_output=True, timeout=120)
    (evidence/'install.stdout').write_bytes(run.stdout)
    (evidence/'install.stderr').write_bytes(run.stderr)
    assert run.returncode == 0, run.stderr[-2000:]
    script = root/'installed/share/doc/freej/skills/freej-edit/scripts/generate_frei0r_catalog.py'
    run = subprocess.run([sys.executable, script, '--capabilities', evidence/'runtime.stdout', '--output', evidence/'generated'],
                         env=env, capture_output=True, timeout=30)
    (evidence/'generator.stdout').write_bytes(run.stdout)
    (evidence/'generator.stderr').write_bytes(run.stderr)
    assert run.returncode == 0, run.stderr
    index = (evidence/'generated/frei0r-index.md').read_text()
    reference = (evidence/'generated/frei0r-reference.md').read_text()
    machine = json.loads((evidence/'generated/frei0r-inventory.json').read_text())
    assert machine['abi_inventory'] == cap['frei0r_inventory']
    assert 'builtin:xfade0r' in index and 'Uncategorized unknown' in index
    assert 'Parameter metadata unavailable' in reference and 'No controls' not in reference
    assert 'Metadata source: `unavailable`' in reference and 'Color model: `unknown`' in reference
    assert machine['authored_use_tags'] == {} and 'Progress alias' not in reference
print('PASS installed generator renders canonical ID unknown controls and honest unavailable metadata', flush=True)
print('2 unknown-inventory checks passed', flush=True)
