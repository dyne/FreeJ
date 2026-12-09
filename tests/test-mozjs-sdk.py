#!/usr/bin/env python3
"""Exercise the SDK consumer with local fixtures and a stubbed release service."""

import io
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import mozjs_sdk as sdk
from musl_inputs import inputs, sha256


class SpiderMonkeySDK(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.stage = self.root / 'producer' / 'stage'
        self.lock = sdk.ENGINE_LOCK.read_text()
        self.name = sdk.library()
        self.archive = self.root / sdk.ASSET
        self.engine = self.root / 'somewhere-else'
        self.write(f'lib/lib{self.name}.a', 'engine fixture')
        self.write(f'include/{self.name}/jsapi.h', 'header fixture')
        meta = f'share/{self.name}'
        config = self.write(f'{meta}/config.status.json', '{}')
        self.write(f'{meta}/engine.lock', self.lock)
        stamp = next(line.split()[4] for line in self.lock.splitlines()
                     if line.startswith('# Release archive sourcestamp:'))
        self.write(f'{meta}/sourcestamp.txt', f'ok\nhttps://example.test/rev/{stamp}\n')
        rows = sdk.input_rows(self.lock) + sdk.input_rows((sdk.TESTS / 'mozjs-probe/musl.lock').read_text())
        self.write(f'{meta}/provenance.json', json.dumps(dict(
            version=sdk.source_pin(self.lock)[2], standalone=True, rust_target='x86_64-unknown-linux-musl',
            sdk=inputs()['sdk'], archive_sha256=sha256(self.stage / f'lib/lib{self.name}.a'),
            config_sha256=sha256(config), verified_downloads={url.rsplit('/', 1)[1]: digest for digest, url in rows},
        )))
        for notice in ('LICENSE', 'licenses.json', 'sourcestamp.txt'):
            self.write(f'share/licenses/mozjs/{notice}', 'notice fixture')

    def write(self, relative, text):
        path = self.stage / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def test_round_trip_after_producer_is_removed(self):
        sdk.pack(self.stage, self.archive)
        shutil.rmtree(self.stage.parent)
        sdk.unpack(self.archive, self.engine)
        self.assertEqual((self.engine / 'stage' / 'include' / self.name / 'jsapi.h').read_text(), 'header fixture')
        self.assertTrue((self.engine / 'stage/share/licenses/mozjs/LICENSE').is_file())

    def test_modified_header_is_rejected(self):
        sdk.pack(self.stage, self.archive)
        self.write(f'include/{self.name}/jsapi.h', 'modified header')
        bad = self.root / 'bad.tar.xz'
        with tarfile.open(bad, 'x:xz') as output:
            output.add(self.stage, arcname='stage')
        with self.assertRaisesRegex(ValueError, 'manifest or file digests differ'):
            sdk.unpack(bad, self.engine)
        self.assertFalse(self.engine.exists())

    def test_archive_rejects_escape_and_links(self):
        for name, kind in [('stage/../../outside', tarfile.REGTYPE), ('stage/link', tarfile.SYMTYPE)]:
            with self.subTest(name=name):
                path = self.root / 'unsafe.tar.xz'
                with tarfile.open(path, 'w:xz') as output:
                    member = tarfile.TarInfo(name)
                    member.type = kind
                    member.linkname = '../outside'
                    output.addfile(member, io.BytesIO())
                with self.assertRaisesRegex(ValueError, 'invalid SDK archive member'):
                    sdk.unpack(path, self.engine)
                self.assertFalse(self.engine.exists())

    def test_fetch_checks_attestation_before_install(self):
        sdk.pack(self.stage, self.archive)
        digest = 'sha256:' + sha256(self.archive)
        row = dict(assets=[dict(name=sdk.ASSET, digest=digest)])
        commands = []

        def gh(command, **_):
            commands.append(command)
            self.assertFalse(self.engine.exists())
            if command[:3] == ['gh', 'release', 'download']:
                shutil.copyfile(self.archive, Path(command[-1]) / sdk.ASSET)
            return subprocess.CompletedProcess(command, 0)

        with patch.object(sdk, 'release', return_value=row), patch.object(sdk.subprocess, 'run', side_effect=gh):
            self.assertEqual(sdk.fetch(self.engine), 0)
        self.assertIn('--cert-identity', commands[1])
        self.assertIn(f'https://github.com/{sdk.PUBLISHER}/{sdk.WORKFLOW}@refs/heads/master', commands[1])
        self.assertTrue((self.engine / 'stage/sdk-manifest.json').is_file())

    def test_bad_release_digest_and_attestation_stop_fetch(self):
        sdk.pack(self.stage, self.archive)
        good = 'sha256:' + sha256(self.archive)

        def gh(command, **_):
            if command[:3] == ['gh', 'release', 'download']:
                shutil.copyfile(self.archive, Path(command[-1]) / sdk.ASSET)
                return subprocess.CompletedProcess(command, 0)
            raise subprocess.CalledProcessError(1, command)

        for digest, error in [('sha256:' + '0' * 64, ValueError), (good, subprocess.CalledProcessError)]:
            row = dict(assets=[dict(name=sdk.ASSET, digest=digest)])
            with self.subTest(error=error), patch.object(sdk, 'release', return_value=row), \
                    patch.object(sdk.subprocess, 'run', side_effect=gh), self.assertRaises(error):
                sdk.fetch(self.engine)
            self.assertFalse(self.engine.exists())

    def test_only_missing_release_allows_bootstrap(self):
        for status in (404, 403, 502):
            error = 'Not Found' if status == 404 else 'Failure'
            result = subprocess.CompletedProcess([], 1, '{}', f'gh: {error} (HTTP {status})\n')
            with self.subTest(status=status), patch.object(sdk.subprocess, 'run', return_value=result):
                if status == 404:
                    self.assertEqual(sdk.fetch(self.engine), 3)
                else:
                    with self.assertRaisesRegex(RuntimeError, 'lookup failed'):
                        sdk.fetch(self.engine)
                self.assertFalse(self.engine.exists())

    def test_stable_two_component_source_pin_is_distinct(self):
        digest = 'f' * 64
        url = f'{sdk.UPSTREAM}/162.0/source/firefox-162.0.source.tar.xz'
        candidate = sdk.SOURCE_ROW.sub(f'{digest} {url}', self.lock)
        self.assertEqual(sdk.library(candidate), 'mozjs-162')
        self.assertEqual(sdk.source_pin(candidate), (digest, url, '162.0'))
        self.assertNotEqual(sdk.identity(candidate), sdk.identity(self.lock))


if __name__ == '__main__':
    unittest.main()
