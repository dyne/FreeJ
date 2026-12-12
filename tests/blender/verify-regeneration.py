"""Verify byte-for-byte regeneration separately from the offline CTest contract."""
import argparse
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--blender', required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
here = Path(__file__).resolve().parent
out = args.output.resolve()
assert not out.exists(), 'Choose a new empty output path outside source'
subprocess.run([args.blender, '-b', '--factory-startup', '--python-exit-code', '1',
                '--python', str(here/'export-fixture.py'), '--', str(out)], check=True)
subprocess.run([sys.executable, str(here/'derive-fixtures.py'), str(out)], check=True)
subprocess.run([sys.executable, str(here/'test-export-fixture.py'), str(out)], check=True)
expected = here/'fixtures'
names = {p.name for p in expected.iterdir()}
assert names == {p.name for p in out.iterdir()}
for name in sorted(names):
    assert (out/name).read_bytes() == (expected/name).read_bytes(), name
print('Regeneration: all 10 fixture files match byte-for-byte (8 GLBs, pose JSON, checksums)')
