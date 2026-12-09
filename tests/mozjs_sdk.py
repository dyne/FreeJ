#!/usr/bin/env python3
"""Package and verify the portable musl SpiderMonkey SDK used by CI."""

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import tarfile
import tempfile

from musl_inputs import inputs, sha256

TESTS = Path(__file__).resolve().parent
ENGINE_LOCK = TESTS / 'mozjs-probe/engine.lock'
REPO = TESTS.parent
UPSTREAM = 'https://ftp.mozilla.org/pub/firefox/releases'
RELEASE_FEED = 'https://product-details.mozilla.org/1.0/firefox_versions.json'
MOZILLA_RELEASE_KEY = '14F26682D0916CDD81E37B6D61B7B526D98F0353'
PUBLISHER = 'dyne/freej'
WORKFLOW = '.github/workflows/mozjs-sdk.yml'
ASSET = 'mozjs-sdk-linux-amd64-musl.tar.xz'
VERSION = r'[0-9]+\.[0-9]+(?:\.[0-9]+)?'
SOURCE_ROW = re.compile(r'(?m)^([a-f0-9]{64}) (' + re.escape(UPSTREAM) +
                        r'/(' + VERSION + r')/source/firefox-\3\.source\.tar\.xz)$')
RECIPE_FILES = (
    'tests/legacy-linux-sdk.lock', 'tests/legacy-linux-sdk.py', 'tests/musl-inputs.lock',
    'tests/musl_inputs.py', 'tests/mozjs-inputs.sh', 'tests/mozjs-linux-sdk.sh',
    'tests/mozjs-musl-build.sh', 'tests/mozjs-stage-provenance.py', 'tests/mozjs_sdk.py',
    'tests/mozjs-probe/musl.lock', 'tests/mozjs-probe/native-stack-static.patch',
    '.github/scripts/build-mozjs-sdk.sh', WORKFLOW,
)


def source_pin(lock):
    rows = SOURCE_ROW.findall(lock)
    if len(rows) != 1:
        raise ValueError('expected one locked Firefox source archive')
    return rows[0]  # sha256, URL, release version


def library(lock=None):
    version = source_pin(ENGINE_LOCK.read_text() if lock is None else lock)[2]
    return 'mozjs-' + version.split('.')[0]


def input_rows(lock):
    return [line.split() for line in lock.splitlines() if line.strip() and not line.startswith('#')]


def identity(lock):
    # Comments such as the source stamp are verified separately. Hash inputs
    # rather than checkout paths so the same candidate can later be pinned.
    evidence = dict(engine=input_rows(lock), recipes={path: sha256(REPO / path) for path in RECIPE_FILES})
    digest = hashlib.sha256(json.dumps(evidence, sort_keys=True).encode()).hexdigest()
    return f'mozjs-sdk-{source_pin(lock)[2]}-{digest}'


def materialize_notices(source, obj, stage):
    notices = stage / 'share/licenses/mozjs'
    notices.mkdir(parents=True, exist_ok=True)
    for path in (source / 'LICENSE', source / 'sourcestamp.txt', obj / 'licenses.json'):
        shutil.copyfile(path, notices / path.name)
    shutil.copytree(source / 'toolkit/content/licenses', notices / 'licenses', dirs_exist_ok=True)
    for pattern in ('third_party/rust/*/LICENSE*', 'third_party/rust/*/COPYING*',
                    'third_party/rust/*/NOTICE*', 'js/src/*/LICENSE*', 'js/src/zydis/*/LICENSE*',
                    'mozglue/static/*/LICENSE*', 'intl/icu*/LICENSE*'):
        for path in source.glob(pattern):
            if path.is_file():
                target = notices / path.relative_to(source)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, target)


def stage_files(stage):
    files = {}
    for path in sorted(stage.rglob('*')):
        if path.is_symlink() or not (path.is_dir() or path.is_file()):
            raise ValueError(f'nonportable SDK member: {path}')
        if path.is_file() and path != stage / 'sdk-manifest.json':
            files[path.relative_to(stage).as_posix()] = sha256(path)
    return files


def validate_stage(stage, lock):
    version = source_pin(lock)[2]
    name = library(lock)
    metadata = stage / 'share' / name
    proof = json.loads((metadata / 'provenance.json').read_text())
    files = stage_files(stage)
    download_rows = input_rows(lock) + input_rows((TESTS / 'mozjs-probe/musl.lock').read_text())
    expected_downloads = {url.rsplit('/', 1)[1]: digest for digest, url in download_rows}
    if (proof['version'] != version or not proof['standalone'] or
            proof['rust_target'] != 'x86_64-unknown-linux-musl' or
            proof['verified_downloads'] != expected_downloads or
            any(proof['sdk'][key] != value for key, value in inputs()['sdk'].items())):
        raise ValueError('SpiderMonkey SDK inputs do not match the locks')
    source_stamp = re.search(r'(?m)^# Release archive sourcestamp: ([a-f0-9]{40})\b', lock)
    if (source_stamp is None or
            (metadata / 'sourcestamp.txt').read_text().strip().rsplit('/', 1)[-1] != source_stamp[1]):
        raise ValueError('SpiderMonkey SDK source stamp does not match the lock')
    if (files[f'lib/lib{name}.a'] != proof['archive_sha256'] or
            files[f'share/{name}/config.status.json'] != proof['config_sha256']):
        raise ValueError('SpiderMonkey SDK archive or configuration differs from producer proof')
    for member in (f'include/{name}/jsapi.h', f'share/{name}/engine.lock', 'share/licenses/mozjs/LICENSE',
                   'share/licenses/mozjs/licenses.json', 'share/licenses/mozjs/sourcestamp.txt'):
        if member not in files:
            raise ValueError(f'missing SDK member: {member}')
    if input_rows((metadata / 'engine.lock').read_text()) != input_rows(lock):
        raise ValueError('embedded engine lock differs')
    return {'version': 1, 'input': identity(lock), 'files': files}


def pack(stage, archive):
    lock = ENGINE_LOCK.read_text()
    manifest = validate_stage(stage, lock)
    (stage / 'sdk-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    with tarfile.open(archive, 'x:xz', preset=3) as bundle:
        bundle.add(stage, arcname='stage')


def unpack(archive, engine):
    if engine.exists():
        raise ValueError(f'SDK destination already exists: {engine}')
    with tempfile.TemporaryDirectory(prefix='.mozjs-sdk-', dir=engine.parent) as temp:
        with tarfile.open(archive, 'r:xz') as bundle:
            members = set()
            for entry in bundle.getmembers():
                path = PurePosixPath(entry.name)
                if (not path.parts or path.parts[0] != 'stage' or '..' in path.parts or
                        path in members or not (entry.isfile() or entry.isdir())):
                    raise ValueError(f'invalid SDK archive member: {entry.name}')
                members.add(path)
            bundle.extractall(temp, filter='data')
        stage = Path(temp) / 'stage'
        manifest = json.loads((stage / 'sdk-manifest.json').read_text())
        if manifest != validate_stage(stage, ENGINE_LOCK.read_text()):
            raise ValueError('SDK manifest or file digests differ from the expected inputs')
        (stage.parent).rename(engine)


def release(tag):
    result = subprocess.run(['gh', 'api', f'repos/{PUBLISHER}/releases/tags/{tag}'],
                            capture_output=True, text=True, timeout=60)
    if result.returncode:
        if result.stderr.strip() == 'gh: Not Found (HTTP 404)':
            return None
        raise RuntimeError(f'GitHub release lookup failed: {result.stderr.strip()}')
    row = json.loads(result.stdout)
    if row['tag_name'] != tag or row['draft']:
        raise ValueError(f'unexpected release state for {tag}')
    return row


def fetch(engine):
    tag = identity(ENGINE_LOCK.read_text())
    row = release(tag)
    if row is None:
        print(f'No published SDK for {tag}')
        return 3
    assets = [asset for asset in row['assets'] if asset['name'] == ASSET]
    if len(assets) != 1 or not re.fullmatch(r'sha256:[a-f0-9]{64}', assets[0].get('digest') or ''):
        raise ValueError(f'{tag} has no SDK with a SHA-256 digest')
    with tempfile.TemporaryDirectory(prefix='.mozjs-release-', dir=engine.parent) as temp:
        archive = Path(temp) / ASSET
        subprocess.run(['gh', 'release', 'download', tag, '--repo', PUBLISHER,
                        '--pattern', ASSET, '--dir', temp], check=True, timeout=600)
        if 'sha256:' + sha256(archive) != assets[0]['digest']:
            raise ValueError(f'GitHub reported different SDK bytes for {tag}')
        subprocess.run(['gh', 'attestation', 'verify', str(archive), '--repo', PUBLISHER,
                        '--cert-identity', f'https://github.com/{PUBLISHER}/{WORKFLOW}@refs/heads/master',
                        '--deny-self-hosted-runners'], check=True, timeout=120)
        unpack(archive, engine)
    print(f'Installed verified SpiderMonkey SDK {tag}')
    return 0


def download(url, path):
    # Redirects remain on HTTPS and this staging directory is job-owned.
    subprocess.run(['curl', '--fail', '--silent', '--show-error', '--location',
                    '--proto', '=https', '--proto-redir', '=https', '--retry', '2',
                    '--connect-timeout', '10', '--max-time', '900', '--output', str(path), url], check=True)


def signed_source(version, folder):
    release_url = f'{UPSTREAM}/{version}'
    for name in ('KEY', 'SHA256SUMS', 'SHA256SUMS.asc'):
        download(f'{release_url}/{name}', folder / name)
    homedir = folder / 'gpg'
    homedir.mkdir(mode=0o700)
    gpg = ['gpg', '--no-autostart', '--batch', '--homedir', str(homedir)]
    keyring = homedir / 'release.gpg'
    subprocess.run([*gpg, '--dearmor', '--output', str(keyring), str(folder / 'KEY')], check=True)
    status = subprocess.check_output([*gpg, '--no-default-keyring', '--keyring', str(keyring),
        '--status-fd', '1', '--verify', str(folder / 'SHA256SUMS.asc'), str(folder / 'SHA256SUMS')], text=True)
    if not any(row.startswith('[GNUPG:] VALIDSIG ') and row.split()[-1] == MOZILLA_RELEASE_KEY
               for row in status.splitlines()):
        raise ValueError('source checksums were not signed by the pinned Mozilla release key')
    filename = f'firefox-{version}.source.tar.xz'
    matches = re.findall(r'(?m)^([a-f0-9]{64})\s+source/' + re.escape(filename) + r'$',
                         (folder / 'SHA256SUMS').read_text())
    if len(matches) != 1:
        raise ValueError('signed checksums omit the exact Firefox source archive')
    return matches[0], f'{release_url}/source/{filename}'


def prepare(channel, work, github_output):
    lock = ENGINE_LOCK.read_text()
    version = source_pin(lock)[2]
    work.mkdir()
    if channel == 'stable':
        download(RELEASE_FEED, work / 'versions.json')
        latest = json.loads((work / 'versions.json').read_text())['LATEST_FIREFOX_VERSION']
        if not re.fullmatch(VERSION, latest):
            raise ValueError(f'unexpected stable Firefox version: {latest!r}')
        def components(release_version):
            parts = [int(value) for value in release_version.split('.')]
            return (parts + [0])[:3]

        if components(latest) <= components(version):
            print(f'Locked Firefox {version} already covers stable {latest}')
            return
        version = latest
        digest, url = signed_source(version, work)
        lock = SOURCE_ROW.sub(f'{digest} {url}', lock)
    tag = identity(lock)
    if release(tag) is not None:
        print(f'Already published {tag}')
        return
    if channel == 'stable':
        filename = url.rsplit('/', 1)[1]
        archive = work / filename
        download(url, archive)
        if sha256(archive) != digest:
            raise ValueError('Firefox source differs from its signed checksum')
        # Current source tarballs name the root firefox-<version>.
        stamp = subprocess.check_output(['tar', '-xOf', archive, f'firefox-{version}/sourcestamp.txt'],
                                        text=True).strip().rsplit('/', 1)[-1]
        if not re.fullmatch(r'[a-f0-9]{40}', stamp):
            raise ValueError('invalid Firefox source stamp')
        lock = f'# Firefox Release {version}\n# Release archive sourcestamp: {stamp}\n' + '\n'.join(
            line for line in lock.splitlines() if line and not line.startswith('#')) + '\n'
        ENGINE_LOCK.write_text(lock)
    with github_output.open('a') as output:
        output.write(f'tag={tag}\nversion={version}\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('library')
    for name, paths in [('pack', ('stage', 'archive')), ('unpack', ('archive', 'engine')),
                        ('fetch', ('engine',))]:
        command = commands.add_parser(name)
        for path in paths:
            command.add_argument(path, type=Path)
    candidate = commands.add_parser('prepare')
    candidate.add_argument('channel', choices=['pinned', 'stable'])
    candidate.add_argument('work', type=Path)
    candidate.add_argument('github_output', type=Path)
    args = parser.parse_args()
    match args.command:
        case 'library':
            print(library())
        case 'pack':
            pack(args.stage, args.archive)
        case 'unpack':
            unpack(args.archive, args.engine)
        case 'fetch':
            return fetch(args.engine)
        case 'prepare':
            prepare(args.channel, args.work, args.github_output)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
