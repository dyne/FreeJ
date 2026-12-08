#!/usr/bin/env python3
"""Build the locked upstream portable all bundle, independent of sibling trees."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

from musl_inputs import inputs, sdk_identity, sha256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('work', type=Path, help='new work directory; stage/ is the target prefix')
    parser.add_argument('--source-archive', type=Path, help='optional checksum-verified source cache')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    sdk = sdk_identity()  # Reject mismatched inputs before downloads or build mutations.
    locked = inputs()['frei0r']
    work = args.work.resolve()
    work.mkdir()
    archive = work / 'frei0r-source.tar.gz'
    if args.source_archive:
        shutil.copyfile(args.source_archive, archive)
    else:
        subprocess.run(['curl', '--fail', '--silent', '--show-error', '--location',
                        '--retry', '3', '--connect-timeout', '10', '--max-time', '180',
                        locked['url'], '--output', str(archive)], check=True)
    if sha256(archive) != locked['sha256']:
        raise ValueError('frei0r source SHA256 does not match musl-inputs.lock')
    with tarfile.open(archive) as source:
        source.extractall(work, filter='data')
    root = work / ('frei0r-' + locked['revision'])
    packager = root / 'cmake/package-linux-portable.py'
    subprocess.run(['python3', str(packager), 'build', locked['version'], 'x86_64',
                    str(work / 'build'), str(work / 'stage'), '--jobs', str(args.jobs)], check=True)
    spec = importlib.util.spec_from_file_location('portable', packager)
    portable = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(portable)
    stage = work / 'stage'
    manifest = json.loads((stage / 'manifest.json').read_text())
    for key in ('version', 'sha256'):
        if manifest['sdk_' + key] != sdk[key]:
            raise ValueError('portable packager SDK identity disagrees with FreeJ')
    if manifest['target'] != sdk['target']:
        raise ValueError('portable packager target disagrees with FreeJ')
    # Keep upstream omission reasons alongside its target catalog, also for a
    # single-architecture build that never invokes the four-target pack step.
    (stage / 'omissions.json').write_text(json.dumps(portable.EXCLUDED, indent=2) + '\n')
    licenses = stage / 'share/licenses/frei0r'
    licenses.mkdir(parents=True)
    for name in ('COPYING', 'COPYING.LIB'):
        if (root / name).is_file():
            shutil.copyfile(root / name, licenses / name)
    # Cairo and its dependencies remain SDK inputs, with their original notices.
    sdk_root = Path(os.environ['CC']).resolve().parents[2] / sdk['target']
    shutil.copytree(sdk_root / 'share/licenses', stage / 'share/licenses/dyne-musl')
    files = {str(p.relative_to(stage)): sha256(p) for p in sorted(stage.rglob('*')) if p.is_file()}
    proof = dict(schema_version=1, source=locked, sdk=sdk,
                 bundle_profile='all', cairo=True, files=files,
                 recipes={str(Path(__file__).name): sha256(__file__),
                          'musl_inputs.py': sha256(Path(__file__).with_name('musl_inputs.py')),
                          'musl-inputs.lock': sha256(Path(__file__).with_name('musl-inputs.lock'))})
    (stage / 'provenance.json').write_text(json.dumps(proof, indent=2) + '\n')
    print('Locked portable stage:', stage, 'plugins=', manifest['plugin_count'])


if __name__ == '__main__':
    main()
