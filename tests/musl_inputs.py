"""One locked target identity shared by FreeJ, SpiderMonkey and frei0r recipes."""
import hashlib
import json
import os
from pathlib import Path
import subprocess

LOCK = Path(__file__).with_name('musl-inputs.lock')


def sha256(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def inputs():
    return json.loads(LOCK.read_text())


def portable_sdk_identity(sdk):
    # Compiler paths are runner-local. Compare the tool names and exact bytes.
    return sdk | {'compilers': {Path(path).name: digest for path, digest in sdk['compilers'].items()}}


def sdk_identity(cc=None, cxx=None):
    expected = inputs()['sdk']
    for key, field in [('MUSL_VERSION', 'version'), ('MUSL_SHA256', 'sha256')]:
        if os.environ.get(key) != expected[field]:
            raise ValueError(f'{key} must match locked SDK {expected[field]}')
    compilers = [Path(value).resolve(strict=True) for value in
                 (cc or os.environ['CC'], cxx or os.environ['CXX'])]
    for compiler in compilers:
        triple = subprocess.check_output([compiler, '-dumpmachine'], text=True).strip()
        if triple != expected['target']:
            raise ValueError(f'{compiler}: expected target {expected["target"]}, got {triple}')
    if compilers[0].parent != compilers[1].parent:
        raise ValueError('CC and CXX must come from the same locked SDK')
    return dict(expected, compilers={str(path): sha256(path) for path in compilers})


if __name__ == '__main__':
    print(json.dumps(sdk_identity(), indent=2))
