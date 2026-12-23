"""tools/hyperv/relay.py's Front over a stand-in for relay.cpp's program, on this loopback, and
what tools/hyperv/hv_hello.py asks of Windows."""
import importlib.util
import io
import os
from pathlib import Path
import socket
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]


def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools' / 'hyperv' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


relay = load('relay')
hv_hello = load('hv_hello')

# Says its words, then gives back what it gets: a stream until its end, or datagrams.
STAND_IN = '''
import sys
words = ' '.join(sys.argv[1:]).encode()
get, put = sys.stdin.buffer, sys.stdout.buffer
if sys.argv[2] == 'tcp':
    put.write(words + b'|' + get.read())
else:
    while head := get.read(2):
        data = words + b'|' + get.read(int.from_bytes(head, 'little'))
        put.write(len(data).to_bytes(2, 'little') + data)
        put.flush()
'''


class Front(unittest.TestCase):
    def setUp(self):
        held = tempfile.TemporaryDirectory()
        self.addCleanup(held.cleanup)
        self.addCleanup(mock.patch.stopall)
        mock.patch.object(relay, 'WINDOWS', held.name).start()
        self.alive = True
        self.front = relay.Front([sys.executable, '-c', STAND_IN], 9, '127.0.0.1',
                                 lambda: self.alive, 'far')
        self.addCleanup(self.front.close)

    def port(self, kind):
        with socket.socket(socket.AF_INET, kind) as probe:
            probe.bind(('127.0.0.1', 0))
            return probe.getsockname()[1]

    def test_a_connection_is_carried_both_ways_and_each_end_closed(self):
        port = self.port(socket.SOCK_STREAM)
        self.front.tcp(port)
        for text in (b'one', b'two' * 100000):
            with socket.create_connection(('127.0.0.1', port), timeout=10) as client:
                client.sendall(text)
                client.shutdown(socket.SHUT_WR)
                got = b''
                while data := client.recv(65536):
                    got += data
            self.assertTrue(got == b'9 tcp far %d|' % port + text)

    def test_datagrams_keep_their_ends_and_their_client(self):
        port = self.port(socket.SOCK_DGRAM)
        self.front.udp(port)
        clients = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2)]
        for number, client in enumerate(clients):
            self.addCleanup(client.close)
            client.settimeout(10)
            client.sendto(b'a%d' % number, ('127.0.0.1', port))
            client.sendto(b'', ('127.0.0.1', port))
        for number, client in enumerate(clients):
            self.assertEqual([client.recv(99) for _ in range(2)],
                             [b'9 udp far %d|a%d' % (port, number), b'9 udp far %d|' % port])
        self.assertEqual(len(self.front.started), 2)

    def test_nothing_is_started_once_the_run_is_over(self):
        self.alive = False
        port = self.port(socket.SOCK_STREAM)
        self.front.tcp(port)
        with socket.create_connection(('127.0.0.1', port), timeout=10) as client:
            self.assertEqual(client.recv(9), b'')
        self.assertEqual(self.front.started, [])

    def test_closing_ends_the_relays_and_leaves_no_descriptor(self):
        held = len(os.listdir('/proc/self/fd'))
        stream, datagram = self.port(socket.SOCK_STREAM), self.port(socket.SOCK_DGRAM)
        self.front.tcp(stream)
        self.front.udp(datagram)
        with socket.create_connection(('127.0.0.1', stream), timeout=10) as client, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as other:
            other.settimeout(10)
            other.sendto(b'x', ('127.0.0.1', datagram))
            other.recv(99)
            client.settimeout(10)
            while len(self.front.started) < 2:
                time.sleep(0.01)
            self.front.close()
            self.assertEqual(client.recv(9), b'')
        self.assertTrue(all(made.returncode is not None for made in self.front.started))
        self.assertEqual(len(os.listdir('/proc/self/fd')), held)

    def test_a_datagram_cut_short_is_none(self):
        self.assertEqual(relay.framed(b'abc'), b'\x03\x00abc')
        self.assertEqual(relay.unframed(io.BytesIO(b'\x03\x00abc')), b'abc')
        for cut in (b'', b'\x03', b'\x03\x00ab'):
            self.assertIsNone(relay.unframed(io.BytesIO(cut)))


class Windows(unittest.TestCase):
    """The name is used only if it leads to this run's image."""

    def names(self, *whom):
        machine = mock.Mock()
        machine.windows_curl.side_effect = whom
        with mock.patch('builtins.print'):
            why = hv_hello.by_name(machine, '172.20.1.2', 'fe80::1', 'sha256//x')
        return why, [call.args[0] for call in machine.windows_curl.call_args_list]

    def test_the_images_name_is_asked_for_over_both_schemes(self):
        page = (0, 'Hello from vtr!\n', '172.20.1.2 1.1')
        why, asked = self.names((28, '', '172.20.1.2 0'), page, (28, '', 'fe80::1%23 0'), page)
        self.assertIsNone(why)
        self.assertEqual(asked, ['telnet://vtr.local:80', 'http://vtr.local/',
                                 'telnet://vtr.local:443', 'https://vtr.local/'])

    def test_another_machine_of_that_name_is_sent_nothing(self):
        for whom in ('192.168.1.9 0', ' 0', 'fe80::2%23 0'):
            why, asked = self.names((28, '', whom))
            self.assertIn('not to the image', why)
            self.assertEqual(asked, ['telnet://vtr.local:80'])

    def test_curl_has_no_proxy_no_configuration_and_an_end(self):
        machine = hv_hello.Machine.__new__(hv_hello.Machine)
        machine.run = mock.Mock(alive=lambda: True)
        with mock.patch.object(hv_hello.subprocess, 'run') as ran:
            ran.return_value = mock.Mock(returncode=0, stdout=b'page\n\n172.20.1.2 1.1')
            self.assertEqual(machine.windows_curl('http://vtr.local/', '-k'),
                             (0, 'page\n', '172.20.1.2 1.1'))
            command = ran.call_args.args[0]
            for option in ('-q', '--noproxy', '-k'):
                self.assertIn(option, command)
            self.assertEqual(command[command.index('--max-time') + 1], '10')
            machine.run.alive = lambda: False
            ran.reset_mock()
            with self.assertRaises(SystemExit):
                machine.windows_curl('http://vtr.local/')
            ran.assert_not_called()


class Limits(unittest.TestCase):
    def problems(self, answers, now, silent_max=15, failed_max=5):
        """What `answers`, (time, right) each, are found to be at `now`."""
        seen = hv_hello.Answers(['HTTP/1.1'], 100)
        for at, right in answers:
            seen.add('HTTP/1.1', right, at)
        return seen.problems(now, silent_max, failed_max)

    def test_a_silence_counts_wherever_it_lies(self):
        self.assertEqual(self.problems([(101, True), (116, True), (120, True)], 121), [])
        for answers, now in (([(101, True), (116.5, True), (117, True)], 118),  # between two
                             ([(115.5, True), (116, True)], 117),               # at the start
                             ([(101, True), (103, False)], 116.5)):             # at the end
            self.assertEqual(self.problems(answers, now),
                             ['HTTP/1.1: no answer for 15.5 s, over 15'])

    def test_failures_count_though_answers_come_between(self):
        turns = [(101 + n, n % 2 == 0) for n in range(13)]  # 6 of them failed
        self.assertEqual(self.problems(turns, 114), ['HTTP/1.1: 6 failed, over 5'])
        self.assertEqual(self.problems(turns, 114, failed_max=6), [])

    def test_a_protocol_that_was_never_answered_is_wrong_in_a_short_run_too(self):
        self.assertEqual(self.problems([(101, False)], 102), ['HTTP/1.1: never answered'])


if __name__ == '__main__':
    unittest.main()
