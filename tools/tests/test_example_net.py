"""tools/netns/example_net.py: what a driver shows, and when it skips. The network itself is
tested by its users, the examples of ethernet, ip, linklocal, mdns, tcp and udp.
Mutations: tools/tests/example_net_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'netns'))
import example_net as net  # noqa: E402


class ExampleNet(unittest.TestCase):
    def setUp(self):
        self.said = io.StringIO()
        redirect = contextlib.redirect_stdout(self.said)
        redirect.__enter__()
        self.addCleanup(redirect.__exit__, None, None, None)
        for patch in (mock.patch.object(sys, 'argv', ['driver.py', '/a b/first']),
                      mock.patch.object(net, '_devices', []),
                      mock.patch.object(net, '_sudo', False),
                      mock.patch.dict(net.os.environ)):
            patch.start()
            self.addCleanup(patch.stop)
        net.os.environ.pop('VTR_IN_NETNS', None)

    def enter(self, missing=(), unshare=0, sudo=False):
        """What enter('ping') says, and whether it then goes into the namespace."""
        with mock.patch.object(net.shutil, 'which', lambda name: name not in missing), \
             mock.patch.object(net.subprocess, 'run',
                               return_value=subprocess.CompletedProcess([], unshare)), \
             mock.patch.object(net.netns, 'reexec_in_netns') as reexec:
            net.enter('ping', sudo=sudo)
        reexec.assert_called_once_with(mount=sudo)

    def assert_skips(self, why, call):
        with self.assertRaises(SystemExit) as end:
            call()
        self.assertEqual(end.exception.code, 77)
        self.assertEqual(self.said.getvalue().splitlines()[-1], 'SKIP: ' + why)

    def test_enter_shows_the_command_that_makes_the_network(self):
        self.enter()
        self.assertEqual(self.said.getvalue(), '$ unshare -rn\n')

    def test_on_the_readers_own_network_sudo_stands_before_what_needs_root(self):
        self.enter(sudo=True)
        self.assertEqual(self.said.getvalue(), '')
        self.assertEqual([net.prompt(line) for line in ('ip link', './first', 'dig x')],
                         ['$ sudo ip link', '$ sudo ./first', '$ dig x'])
        net.show('echo hello')
        self.assertEqual(self.said.getvalue(), '$ echo hello\nhello\n')

    def test_a_machine_without_a_program_skips(self):
        for name in ('unshare', 'ip', 'ping'):
            with self.subTest(name):
                self.assert_skips('no ' + name, lambda name=name: self.enter(missing=(name,)))

    def test_a_machine_that_gives_no_namespace_skips(self):
        self.assert_skips('this system gives no network namespace', lambda: self.enter(unshare=1))

    def test_inside_the_namespace_nothing_is_looked_for_again(self):
        net.os.environ['VTR_IN_NETNS'] = '1'
        self.enter(missing=('unshare', 'ip', 'ping'), unshare=1)

    def test_a_machine_without_the_device_skips(self):
        with mock.patch('builtins.open', side_effect=PermissionError(13, 'Permission denied')):
            for kind in ('tun', 'tap'):
                self.assert_skips('this system gives no %s device (Permission denied)'
                                  % kind.upper(), lambda kind=kind: net.add_device('x', kind))

    def add_device(self, status=0):
        with mock.patch('builtins.open', mock.mock_open()), \
             mock.patch.object(net.fcntl, 'ioctl') as ioctl, \
             mock.patch.object(net, 'show', return_value=status) as show:
            try:
                net.add_device('tap0', 'tap', '192.0.2.1/24', '2001:db8::1/64')
            finally:
                self.shown = [call.args[0] for call in show.call_args_list]
        self.assertEqual(ioctl.call_args.args[2][16:18], b'\x02\x10')  # IFF_TAP | IFF_NO_PI

    def test_a_device_gets_its_addresses_and_then_comes_up(self):
        self.add_device()
        self.assertEqual(self.shown, ['ip tuntap add dev tap0 mode tap',
                                      'ip address add 192.0.2.1/24 dev tap0',
                                      'ip address add 2001:db8::1/64 dev tap0',
                                      'ip link set tap0 up'])

    def test_a_command_that_fails_ends_the_driver_and_is_no_skip(self):
        with self.assertRaises(SystemExit) as end:
            self.add_device(status=2)
        self.assertEqual(end.exception.code, 'failed: ip tuntap add dev tap0 mode tap')

    def test_a_line_names_the_example_as_the_reader_does(self):
        self.assertEqual(net.command_of('echo x | ./first')[-1], "echo x | '/a b/first'")

    def test_show_gives_the_line_what_it_says_and_its_status(self):
        self.assertEqual(net.show('echo "out  "; echo err >&2; exit 3'), 3)
        self.assertEqual(self.said.getvalue(),
                         '# echo "out  "; echo err >&2; exit 3\nout\nerr\n')

    def test_start_shows_the_first_line_and_leaves_the_program_running(self):
        program = net.start('sh -c "echo ready; exec sleep 60"')
        self.assertIsNone(program.poll())
        self.assertEqual(self.said.getvalue(),
                         '# sh -c "echo ready; exec sleep 60" &\nready\n')
        net._stop(program)
        self.assertEqual(program.returncode, -9)
        program.stdout.close()

    def test_start_waits_until_linux_sends_to_the_device(self):
        net._devices.append('tun0')
        flags = [0x1, 0x1, 0x41]
        with mock.patch.object(net, '_flags', side_effect=lambda name: flags.pop(0)):
            net._stop(net.start('echo ready'))
        self.assertEqual(flags, [])

    def test_a_program_that_ends_without_a_word_is_a_failure(self):
        with self.assertRaises(SystemExit) as end:
            net.start('true')
        self.assertEqual(end.exception.code, 'ended at once: true')

    def test_wait_until_ends(self):
        with self.assertRaises(SystemExit) as end, \
             mock.patch.object(net.time, 'monotonic', side_effect=[100, 109, 111]), \
             mock.patch.object(net.time, 'sleep'):
            net.wait_until(lambda: False, 'never', seconds=10)
        self.assertEqual(end.exception.code, 'never')


if __name__ == '__main__':
    unittest.main()
