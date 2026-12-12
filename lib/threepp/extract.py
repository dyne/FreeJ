#!/usr/bin/env python3
"""Verify the offline slice or reproduce it from the exact upstream archive."""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile
import tempfile

root = Path(__file__).resolve().parent
def digest(data): return hashlib.sha256(data).hexdigest()
def require(condition, message):
    if not condition: raise ValueError(message)
def unpack_bytes(path, prefix):
    result = {}
    with tarfile.open(path, 'r:gz') as archive:
        for item in archive.getmembers():
            if item.isdir(): continue
            require(item.isfile() and item.name.startswith(prefix), 'non-regular or unexpected archive path: ' + item.name)
            name = item.name[len(prefix):]
            require(name and '..' not in Path(name).parts and not Path(name).is_absolute(), 'invalid path')
            require(name not in result, 'duplicate archive path')
            result[name] = archive.extractfile(item).read()
    return result
def pack(path, payload):
    with path.open('wb') as output:
        with gzip.GzipFile(filename='', fileobj=output, mode='wb', mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode='w') as archive:
                for name, data in sorted(payload.items()):
                    info = tarfile.TarInfo('threepp-playback/' + name)
                    info.size = len(data); info.mode = 0o644; info.mtime = 0
                    archive.addfile(info, io.BytesIO(data))
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--upstream', type=Path, help='local pinned upstream tar.gz; never downloaded')
    parser.add_argument('--repack', type=Path, help='reproduce playback.tar.gz at this new path')
    args = parser.parse_args()
    manifest = json.loads((root / 'manifest.json').read_text())
    archive_path = root / 'playback.tar.gz'
    require(digest(archive_path.read_bytes()) == manifest['archive_sha256'], 'playback archive checksum mismatch')
    require(digest((root / 'playback.patch').read_bytes()) == manifest['patch_sha256'], 'patch checksum mismatch')
    payload = unpack_bytes(archive_path, 'threepp-playback/')
    require(set(payload) == set(manifest['files']), 'manifest file coverage mismatch')
    require(set(manifest['sources']) == {p for p, f in manifest['files'].items() if f['kind'] == 'source'}, 'source list mismatch')
    require(set(manifest['shaders']) == {p for p, f in manifest['files'].items() if f['kind'] == 'shader'}, 'shader list mismatch')
    for path, fields in manifest['files'].items():
        require(digest(payload[path]) == fields['sha256'], 'file checksum mismatch: ' + path)
        require(fields['consumers'], 'missing consumer: ' + path)
    for path in ['LICENSE', 'notices/glad-LICENSE', 'notices/json-LICENSE.MIT', 'notices/threejs-LICENSE', 'notices/Apache-2.0']:
        require(path in payload and len(payload[path]) > 500, 'missing full license: ' + path)
    for key in ['SOURCES', 'SHADERS']:
        expected = 'set(FREEJ_BLENDER_' + key + '\n' + ''.join('    "' + p + '"\n' for p in manifest[key.lower()]) + ')'
        require(expected in (root / 'sources.cmake').read_text(), 'CMake list mismatch: ' + key)
    if args.upstream:
        require(digest(args.upstream.read_bytes()) == manifest['upstream']['archive_sha256'], 'upstream archive checksum mismatch')
        original = unpack_bytes(args.upstream, 'threepp-' + manifest['upstream']['commit'] + '/')
        with tempfile.TemporaryDirectory(prefix='freej-threepp-') as scratch:
            destination = Path(scratch)
            for path, fields in manifest['files'].items():
                output = destination / path
                output.parent.mkdir(parents=True, exist_ok=True)
                if fields['upstream_path']:
                    data = original[fields['upstream_path']]
                    require(digest(data) == fields['upstream_sha256'], 'pinned source mismatch: ' + path)
                else:
                    data = payload[path]
                output.write_bytes(data)
            subprocess.run(['patch', '--batch', '-p1', '-i', str(root / 'playback.patch')], cwd=destination, check=True, stdout=subprocess.PIPE)
            for path, fields in manifest['files'].items():
                data = (destination / path).read_bytes()
                require(digest(data) == fields['sha256'], 'patched source mismatch: ' + path)
                payload[path] = data
    if args.repack:
        require(not args.repack.exists(), 'repack destination already exists')
        pack(args.repack, payload)
        require(digest(args.repack.read_bytes()) == manifest['archive_sha256'], 'repacked archive differs')
    print(f"PASS {len(payload)} files, {len(manifest['sources'])} source consumers, {len(manifest['shaders'])} shaders, full notices; offline verification")
if __name__ == '__main__': main()
