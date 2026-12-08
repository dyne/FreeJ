#!/usr/bin/env python3
"""Early rejection contract for the shared target recipes; no SDK download."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from musl_inputs import inputs, sdk_identity


class MuslInputs(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='musl-input-contract-')
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)
        self.cc = self.work / 'gcc'
        self.cxx = self.work / 'g++'
        for path in (self.cc, self.cxx):
            path.write_text('#!/bin/sh\nprintf "%s\\n" x86_64-linux-musl\n')
            path.chmod(0o755)
        sdk = inputs()['sdk']
        self.env = dict(CC=str(self.cc), CXX=str(self.cxx), MUSL_VERSION=sdk['version'],
                        MUSL_SHA256=sdk['sha256'])

    def test_identity(self):
        with patch.dict(os.environ, self.env):
            result = sdk_identity()
        self.assertEqual(result['target'], 'x86_64-linux-musl')
        self.assertEqual(len(result['compilers']), 2)

    def test_recipes_reject_bad_version_digest_and_target_before_build(self):
        recipe = Path(__file__).resolve().parent
        for key, value in [('MUSL_VERSION', 'v3.2.0'), ('MUSL_SHA256', '0' * 64),
                           ('target', 'aarch64-linux-musl')]:
            with self.subTest(key=key):
                env = os.environ | self.env | {'FREEJ_MOZJS_PROFILE': 'musl'}
                if key == 'target':
                    self.cc.write_text('#!/bin/sh\nprintf "%s\\n" aarch64-linux-musl\n')
                else:
                    env[key] = value
                for command in [
                    ['python3', str(recipe / 'frei0r-musl-build.py'), str(self.work / 'bundle')],
                    ['bash', str(recipe / 'mozjs-linux-sdk.sh'), str(self.work / 'engine'), '/missing-host'],
                    ['bash', str(recipe / 'freej-musl-build.sh'), str(self.work / 'freej'),
                     '/missing-engine', str(self.cc), str(self.cxx)],
                ]:
                    result = subprocess.run(command, env=env, text=True, capture_output=True)
                    self.assertNotEqual(result.returncode, 0, result)
                    self.assertIn('must match locked SDK' if key != 'target' else 'expected target',
                                  result.stderr)
                self.assertFalse((self.work / 'bundle').exists())
                self.assertFalse((self.work / 'engine').exists())
                self.assertFalse((self.work / 'freej').exists())

    def test_bad_source_archive_never_builds(self):
        archive = self.work / 'bad.tar.gz'
        archive.write_bytes(b'wrong source')
        command = ['python3', str(Path(__file__).with_name('frei0r-musl-build.py')),
                   str(self.work / 'bundle'), '--source-archive', str(archive)]
        result = subprocess.run(command, env=os.environ | self.env, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('source SHA256 does not match', result.stderr)
        self.assertFalse((self.work / 'bundle/build').exists())


if __name__ == '__main__':
    unittest.main()
