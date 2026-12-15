"""tools/run.py (argument handling, the command per host, the application table) and
qemu_run.py's serve mode (--forward, the user-mode netdev, the serve loop). The boot
itself is the ctest run_serve_uefi (tools/tests/run_serve.py)."""
from pathlib import Path
import contextlib
import importlib.util
import io
import re
import socket
import sys
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import qemu_run  # noqa: E402

# By path, under a name of its own: in one discover run another test imports
# tools/ci/run.py as `run`.
_spec = importlib.util.spec_from_file_location('vtr_run_tool', ROOT / 'tools' / 'run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)

APPS = {
    'demo': {'guest_port': 8000, 'hosts': {
        'linux': {'target': 'demo_linux', 'file': 'demo_linux',
                  'args': ['--if', '{interface}', '--port', '{port}', '--a', '{free_port}',
                           '--b', '{free_port}']},
        'uefi-x86_64': {'target': 'demo_uefi', 'file': 'demo_uefi.img'}}},
    'linux-only': {'hosts': {'linux': {'target': 't', 'file': 't'}}},
}


def quiet(fn, *args):
    """fn(*args) with argparse's messages kept out of the test output."""
    with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
        return fn(*args)


class Arguments(unittest.TestCase):
    def test_defaults_are_the_linux_host_port_8080_and_the_hosts_preset(self):
        a = run.parse_args(['demo'], APPS)
        self.assertEqual((a.host, a.port, a.preset, a.no_build, a.interface),
                         ('linux', 8080, 'linux-gcc', False, 'lo'))
        self.assertEqual(a.build_dir, run.ROOT / 'build' / 'linux-gcc')

    def test_each_host_has_its_preset(self):
        self.assertEqual(run.parse_args(['demo', '--host', 'uefi-x86_64'], APPS).preset,
                         'kvm-x86_64')
        self.assertEqual(run.HOSTS['uefi-aarch64']['preset'], 'qemu-aarch64')

    def test_preset_and_build_dir_override(self):
        a = run.parse_args(['demo', '--preset', 'linux-clang', '--build-dir', '/x'], APPS)
        self.assertEqual((a.preset, a.build_dir), ('linux-clang', Path('/x')))
        a = run.parse_args(['demo', '--preset', 'linux-clang'], APPS)
        self.assertEqual(a.build_dir, run.ROOT / 'build' / 'linux-clang')

    def test_port_is_checked(self):
        self.assertEqual(run.parse_args(['demo', '--port', '65535'], APPS).port, 65535)
        self.assertEqual(run.parse_args(['demo', '--port', '1'], APPS).port, 1)
        for bad in ('0', '65536', 'http', '-1', ''):
            with self.assertRaises(SystemExit, msg=bad):
                quiet(run.parse_args, ['demo', '--port', bad], APPS)

    def test_unknown_app_and_host_are_refused(self):
        with self.assertRaises(SystemExit):
            quiet(run.parse_args, ['nope'], APPS)
        with self.assertRaises(SystemExit):
            quiet(run.parse_args, ['demo', '--host', 'windows'], APPS)

    def test_a_host_the_app_has_no_build_for_is_refused(self):
        with self.assertRaises(SystemExit):
            quiet(run.parse_args, ['linux-only', '--host', 'uefi-x86_64'], APPS)
        self.assertEqual(run.parse_args(['linux-only'], APPS).host, 'linux')


class Commands(unittest.TestCase):
    def test_linux_args_get_port_interface_and_a_fresh_port_per_free_port(self):
        ports = iter([5001, 5002])
        argv = run.linux_command('/b/demo', APPS['demo']['hosts']['linux']['args'], 9000,
                                 'eth1', lambda: next(ports))
        self.assertEqual(argv, ['/b/demo', '--if', 'eth1', '--port', '9000', '--a', '5001',
                                '--b', '5002'])

    def test_two_free_ports_in_one_argument_differ(self):
        ports = iter([1, 2])
        self.assertEqual(run.linux_command('b', ['{free_port},{free_port}'], 0, 'lo',
                                           lambda: next(ports)), ['b', '1,2'])

    def test_free_port_is_a_loopback_port_nothing_holds(self):
        port = run.free_port()
        self.assertTrue(0 < port < 65536)

    def test_linux_host_runs_the_binary_with_its_args(self):
        a = run.parse_args(['demo', '--port', '7000'], APPS)
        cmd, url = run.command(a, APPS, Path('/b/demo_linux'))
        self.assertEqual(cmd[:5], ['/b/demo_linux', '--if', 'lo', '--port', '7000'])
        self.assertEqual(url, 'http://127.0.0.1:7000/')

    def test_qemu_host_serves_with_the_port_forwarded_to_the_guest_port(self):
        a = run.parse_args(['demo', '--host', 'uefi-x86_64', '--port', '7000'], APPS)
        cmd, url = run.command(a, APPS, Path('/b/demo_uefi.img'))
        self.assertEqual(cmd[1:], [str(run.QEMU_RUN), '--image', '/b/demo_uefi.img',
                                   '--arch', 'x86_64', '--serve', '--forward', '7000:8000'])
        self.assertEqual(url, 'http://127.0.0.1:7000/')

    def test_aarch64_host_boots_the_aarch64_arch_and_guest_port_defaults_to_80(self):
        cmd = run.qemu_command('/i.img', run.HOSTS['uefi-aarch64']['arch'], 7000, 80)
        self.assertEqual(cmd[cmd.index('--arch') + 1], 'aarch64')
        apps = {'x': {'hosts': {'uefi-aarch64': {'target': 't', 'file': 'f'}}}}
        a = run.parse_args(['x', '--host', 'uefi-aarch64'], apps)
        cmd, _ = run.command(a, apps, Path('/f'))
        self.assertEqual(cmd[-1], '8080:80')


class Artifact(unittest.TestCase):
    def test_finds_the_one_file_outside_cmakefiles(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'a' / 'CMakeFiles').mkdir(parents=True)
            (Path(d) / 'a' / 'CMakeFiles' / 'x.img').write_text('')
            with self.assertRaises(SystemExit):
                run.find_artifact(d, 'x.img')
            (Path(d) / 'a' / 'x.img').write_text('')
            self.assertEqual(run.find_artifact(d, 'x.img'), Path(d) / 'a' / 'x.img')
            (Path(d) / 'b').mkdir()
            (Path(d) / 'b' / 'x.img').write_text('')
            with self.assertRaises(SystemExit):
                run.find_artifact(d, 'x.img')

    def test_a_directory_of_that_name_is_not_the_artifact(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / 'web_app_linux').mkdir()
            with self.assertRaises(SystemExit):
                run.find_artifact(d, 'web_app_linux')


class AppTable(unittest.TestCase):
    def test_every_entry_names_a_known_host_a_target_a_file_and_known_placeholders(self):
        apps = run.load_apps()
        self.assertIn('web-app', apps)
        for name, app in apps.items():
            self.assertTrue(app['hosts'], name)
            for host, entry in app['hosts'].items():
                self.assertIn(host, run.HOSTS, name)
                self.assertTrue(entry['target'] and entry['file'], (name, host))
                for arg in entry.get('args', []):
                    for field in re.findall(r'{([^}]*)}', arg):
                        self.assertIn(field, ('port', 'interface', 'free_port'), (name, arg))


class Forward(unittest.TestCase):
    def test_host_guest_and_single_port(self):
        self.assertEqual(qemu_run.parse_forward('8080:80'), (8080, 80))
        self.assertEqual(qemu_run.parse_forward('8080'), (8080, 8080))
        self.assertEqual(qemu_run.parse_forward('65535:1'), (65535, 1))

    def test_bad_forwards_are_refused(self):
        for bad in ('', ':', '0:80', '80:0', '65536:80', 'a:80', '1:2:3', '80:'):
            with self.assertRaises(Exception, msg=bad):
                qemu_run.parse_forward(bad)

    def test_user_netdev_forwards_loopback_only(self):
        self.assertEqual(qemu_run.user_netdev([(8080, 80), (8443, 443)]),
                         'user,id=n0,hostfwd=tcp:127.0.0.1:8080-:80,'
                         'hostfwd=tcp:127.0.0.1:8443-:443')
        self.assertEqual(qemu_run.user_netdev([]), 'user,id=n0')

    def test_qemu_command_puts_the_user_netdev_on_virtio_net(self):
        try:
            cmd = qemu_run.qemu_command('esp.img', 'vars.fd',
                                        netdev=qemu_run.user_netdev([(8080, 80)]))
        except SystemExit:
            self.skipTest('the pinned QEMU is not built here')
        i = cmd.index('-netdev')
        self.assertEqual(cmd[i + 1], 'user,id=n0,hostfwd=tcp:127.0.0.1:8080-:80')
        self.assertTrue(cmd[i + 3].startswith('virtio-net-pci,netdev=n0'))

    def test_qemu_command_passes_devices_on_every_uefi_arch(self):
        for arch in ('x86_64', 'aarch64'):
            try:
                cmd = qemu_run.qemu_command('esp.img', 'vars.fd', arch=arch, devices=['ramfb'])
            except SystemExit:
                self.skipTest('the pinned QEMU is not built here')
            i = cmd.index('ramfb')
            self.assertEqual(cmd[i - 1], '-device', arch)

    def test_screen_options_need_a_screendump_and_no_vga_is_x86_only(self):
        for argv in (['--screen-text'], ['--save-screen', 'x.png'],
                     ['--no-vga', '--arch', 'aarch64']):
            with self.assertRaises(SystemExit, msg=argv):
                quiet(qemu_run.main, ['--image', '/nonexistent.img'] + argv)

    def test_forward_with_netdev_or_serve_with_checks_are_refused(self):
        for argv in (['--forward', '1:2', '--netdev', 'user,id=n0'],
                     ['--serve', '--expect', 'x'], ['--serve', '--forbid', 'x'],
                     ['--serve', '--halts'], ['--serve', '--screendump-after', 'x']):
            with self.assertRaises(SystemExit, msg=argv):
                quiet(qemu_run.main, ['--image', '/nonexistent.img'] + argv)

    def test_serve_and_forward_parse(self):
        a = qemu_run.arg_parser().parse_args(['--image', 'i', '--serve', '--forward', '80'])
        self.assertTrue(a.serve)
        self.assertEqual(a.forward, [(80, 80)])


class FakeGuest:
    """wait_exit answers from `script`: None (still running), a status, or an exception."""

    def __init__(self, script):
        self.script = list(script)
        self.reader = self

    def join(self, _timeout):
        pass

    def wait_exit(self, _timeout):
        step = self.script.pop(0)
        if isinstance(step, BaseException):
            raise step
        return step


class Serve(unittest.TestCase):
    def serve(self, script, probes, forwards=((8080, 80),)):
        answers = list(probes)
        asked = []

        def probe(port):
            asked.append(port)
            return answers.pop(0) if answers else True
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = qemu_run.serve(FakeGuest(script), list(forwards), probe, poll=0)
        return status, out.getvalue(), asked

    def test_url_is_printed_once_when_the_guest_answers(self):
        status, out, asked = self.serve([None, None, None, KeyboardInterrupt()],
                                        [False, True])
        self.assertEqual(status, 0)
        self.assertEqual(out.count('qemu_run: ready: http://127.0.0.1:8080/'), 1)
        self.assertEqual(asked, [8080, 8080])
        self.assertIn('forwarding 127.0.0.1:8080 to guest port 80', out)
        self.assertTrue(out.rstrip().endswith('qemu_run: stopped'))

    def test_no_url_before_the_guest_answers(self):
        _, out, _ = self.serve([None, None, KeyboardInterrupt()], [False, False])
        self.assertNotIn('ready', out)

    def test_guest_exit_ends_serving_with_its_status(self):
        status, out, _ = self.serve([None, qemu_run.SUCCESS], [True])
        self.assertEqual(status, 0)
        self.assertIn('guest exited (status 33)', out)
        status, _, _ = self.serve([35], [])
        self.assertEqual(status, 1)

    def test_no_forward_serves_without_probing(self):
        status, out, asked = self.serve([None, KeyboardInterrupt()], [], forwards=())
        self.assertEqual((status, asked), (0, []))
        self.assertNotIn('ready', out)

    def test_http_answers_is_false_when_nothing_listens(self):
        self.assertFalse(qemu_run.http_answers(run.free_port(), timeout=1))

    def listener(self, reply):
        """A loopback listener whose one connection gets `reply` and is closed."""
        s = socket.socket()
        s.bind(('127.0.0.1', 0))
        s.listen(1)

        def answer():
            c, _ = s.accept()
            c.recv(4096)
            c.sendall(reply)
            c.close()
        t = threading.Thread(target=answer, daemon=True)
        t.start()
        self.addCleanup(s.close)
        return s.getsockname()[1]

    def test_http_answers_takes_any_status_line(self):
        port = self.listener(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')
        self.assertTrue(qemu_run.http_answers(port, timeout=2))

    def test_a_connection_closed_without_a_response_is_not_an_answer(self):
        # What a slirp forward does before the guest listens.
        port = self.listener(b'')
        self.assertFalse(qemu_run.http_answers(port, timeout=2))


if __name__ == '__main__':
    unittest.main()
