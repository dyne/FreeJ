#!/usr/bin/env python3
"""Check optional CTest skips versus strict archive isolation without kernel requirements."""
import contextlib
import ctypes
import errno
import importlib.util
import io
import json
from pathlib import Path
import sys
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location('installed_show', Path(__file__).with_name('installed-show.py'))
show = importlib.util.module_from_spec(spec)
spec.loader.exec_module(show)


class IsolationContract(unittest.TestCase):
    def test_verified_unavailable_errors(self):
        for code in (errno.ENOSYS, errno.EOPNOTSUPP, errno.EPERM, errno.EACCES):
            with self.subTest(errno=code), mock.patch.object(ctypes, 'CDLL') as library, \
                    mock.patch.object(ctypes, 'get_errno', return_value=code), contextlib.redirect_stdout(io.StringIO()) as output:
                library.return_value.syscall.return_value = -1
                self.assertEqual(show.probe_child(Path('/unused-probe')), 77)
                result = json.loads(output.getvalue())
                self.assertEqual((result['status'], result['errno']), ('unavailable', code))
                self.assertIn('Landlock ABI query', result['diagnostic'])

    def test_other_probe_errors_fail(self):
        for code in (errno.EINVAL, errno.EBADF, errno.ENOMEM):
            with self.subTest(errno=code), mock.patch.object(ctypes, 'CDLL') as library, \
                    mock.patch.object(ctypes, 'get_errno', return_value=code), contextlib.redirect_stdout(io.StringIO()) as output:
                library.return_value.syscall.return_value = -1
                self.assertEqual(show.probe_child(Path('/unused-probe')), 1)
                self.assertEqual(json.loads(output.getvalue())['status'], 'error')

    def disposition(self, mode, optional):
        args = ['installed-show.py', '--build', '/must-not-install', '--expect', mode]
        if optional:
            args.append('--allow-unavailable-isolation')
        unavailable = dict(status='unavailable', errno=errno.ENOSYS, diagnostic='Landlock ABI query: Function not implemented')
        with mock.patch.object(sys, 'argv', args), mock.patch.object(show, 'probe_landlock', return_value=unavailable), \
                mock.patch.object(show.subprocess, 'run', side_effect=AssertionError('installed before probe disposition')), \
                contextlib.redirect_stdout(io.StringIO()) as output:
            status = show.main()
            self.assertIn('optional checkout isolation unavailable', output.getvalue())
            return status

    def test_direct_on_and_off_fail_closed_before_install(self):
        for mode in ('on', 'off'):
            with self.subTest(mode=mode):
                self.assertEqual(self.disposition(mode, False), 1)

    def test_explicit_optional_on_and_off_return_skip_before_install(self):
        for mode in ('on', 'off'):
            with self.subTest(mode=mode):
                self.assertEqual(self.disposition(mode, True), 77)

    def test_available_facility_preserves_real_asset_failures(self):
        args = ['installed-show.py', '--prefix', '/missing-installed-prefix', '--expect', 'off', '--allow-unavailable-isolation']
        with mock.patch.object(sys, 'argv', args), mock.patch.object(show, 'probe_landlock', return_value=dict(status='available')):
            with self.assertRaises(AssertionError):
                show.main()


if __name__ == '__main__':
    unittest.main()
