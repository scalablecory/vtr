"""The image resource profile is independent of the DNS lab's requested probes."""
from contextlib import ExitStack, redirect_stdout
import importlib.util
import io
from pathlib import Path
import re
import sys
import unittest
from unittest.mock import MagicMock, patch

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    'hello_limits_fixture', ROOT / 'examples/hello-web/tests/hello_qemu_test.py')
hello = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(hello)
LIMITS = ('limits: 32 connections, request head 8192 bytes; at worst 17618 KiB '
          '(tables of 48 TCP connections 144 KiB, TCP buffers 6912 KiB, HTTP 896 KiB, '
          'bodies 8192 KiB, TLS 962 KiB, HTTP/3 512 KiB) of 215 MiB of RAM\n')


class Checked(BaseException):
    """Stop the real caller immediately after its resource validation."""


class HelloLimits(unittest.TestCase):
    def run_caller(self, args, console):
        result = []
        original = hello.check_limits_line

        def check(text, profile):
            result.append(original(text, profile))
            raise Checked()

        with ExitStack() as stack:
            stack.enter_context(redirect_stdout(io.StringIO()))
            stack.enter_context(patch.object(sys, 'argv', ['hello_qemu_test.py'] + args))
            for obj, name in ((hello.netns, 'reexec_in_netns'),
                              (hello.netns, 'setup_tap'), (hello.netns, 'sh'),
                              (hello.ntp_peer, 'own_run_chrony'),
                              (hello.ntp_peer, 'Chronyd'), (hello.netns, 'Dnsmasq'),
                              (hello.tempfile, 'mkdtemp'), (hello, 'boot_command'),
                              (hello.qemu_run, 'output_file')):
                stack.enter_context(patch.object(obj, name))
            stack.enter_context(patch.object(hello.ntp_peer, 'available', return_value=True))
            stack.enter_context(patch.object(hello.netns, 'resolve',
                                            return_value='192.168.100.2'))
            guest = MagicMock()
            guest.poll.return_value = None
            stack.enter_context(patch.object(hello.subprocess, 'Popen', return_value=guest))
            stack.enter_context(patch.object(hello, 'output', return_value=console))
            stack.enter_context(patch.object(hello, 'check_limits_line', side_effect=check))
            with self.assertRaises(Checked):
                hello.main()
        return result[0]

    def test_registered_dns_callers_select_image_profile_without_https_probes(self):
        # Read declarations as inputs, never configure or modify the checkout.
        cmake = (ROOT / 'examples/hello-web/CMakeLists.txt').read_text()
        for name, flag in (('dns6', '--dns6-only'), ('dns6_late', '--dns6-late'),
                           ('dns4', '--dns4-only')):
            with self.subTest(scenario=name):
                command = re.search(r'add_test\(NAME hello_web_qemu_' + name +
                                    r' COMMAND ([^)]*)\)', cmake)[1].split()
                args = command[2:]
                args[0] = 'hello_web.img'
                args[args.index('--arch') + 1] = 'x86_64'
                self.assertIn(flag, args)
                self.assertNotIn('--https', args)
                self.assertIn('--image-https', args)
                self.assertIsNone(self.run_caller(args, LIMITS +
                    'ready: vtr.local serving HTTP and HTTPS at 10 ms since power-on\n'))

    def test_profile_presence_and_absence_ignore_probe_selection(self):
        plain = (LIMITS.replace('17618', '16144').replace('TLS 962', 'TLS 0')
                 .replace(', HTTP/3 512 KiB', ''))
        for profile in (False, True):
            for probes in (False, True):
                for text, has_tls in ((LIMITS, True), (plain, False)):
                    with self.subTest(profile=profile, probes=probes, tls=has_tls):
                        args = ['image.img'] + (['--image-https'] if profile else [])
                        args += ['--https'] if probes else []
                        problem = self.run_caller(args, text +
                            'ready: serving HTTP on http://192.168.100.2/ at 10 ms since '
                            'power-on\n')
                        self.assertEqual(problem is None, profile == has_tls)

    def test_https_image_without_http3_slots_is_refused(self):
        # hello.cpp selects web::h3 with web::https: an HTTPS line without HTTP/3's part.
        no_h3 = LIMITS.replace(', HTTP/3 512 KiB', '').replace('17618', '17106')
        with redirect_stdout(io.StringIO()):
            self.assertIsNone(hello.check_limits_line(LIMITS, True))
            self.assertIsNotNone(hello.check_limits_line(no_h3, True))

    def test_resource_checks_remain_enforced(self):
        for old, new in (('32 connections', '31 connections'), ('8192 bytes', '4096 bytes'),
                         ('48 TCP', '31 TCP'), ('17618', '17628'), ('6912', '6911'),
                         ('896', '895'), ('8192 KiB', '8191 KiB'), ('215 MiB', '1 MiB'),
                         ('HTTP/3 512', 'HTTP/3 0')):
            with self.subTest(resource=old), redirect_stdout(io.StringIO()):
                self.assertIsNotNone(hello.check_limits_line(LIMITS.replace(old, new), True))
