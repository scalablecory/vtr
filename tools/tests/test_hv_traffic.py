"""hv_traffic.py's bounds: whom it asks, how, and until when; and what it calls right."""
import contextlib
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
_SPEC = importlib.util.spec_from_file_location(
    'hv_traffic', ROOT / 'tools' / 'hyperv' / 'hv_traffic.py')
hv_traffic = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(hv_traffic)


class Bounds(unittest.TestCase):
    def test_the_last_address_the_image_said_is_asked(self):
        said = 'address 172.20.1.2 at 6 s\nx\naddress 172.31.9.8 at 70 s\n'
        self.assertEqual(hv_traffic.address_of(said), '172.31.9.8')

    def test_an_address_the_switch_does_not_give_is_refused(self):
        for address in ('8.8.8.8', '172.32.0.1', '192.168.1.1', '127.0.0.1', '::1', 'a.example'):
            with self.assertRaises(SystemExit, msg=address):
                hv_traffic.address_of('address 172.20.1.2 at 1 s\naddress %s at 6 s\n' % address)
        with self.assertRaises(SystemExit):
            hv_traffic.address_of('no lease\n')

    def test_curl_has_no_proxy_no_configuration_and_an_end(self):
        command = hv_traffic.curl_command('172.20.1.2', ['-Z'], 19, '/x', 7)
        self.assertEqual(command, [
            hv_traffic.CURL, '-q', '-sS', '--noproxy', '*', '-Z', '--max-time', '7',
            'http://172.20.1.2:19/x'])
        for seconds in (0, -1, hv_traffic.CALL_SECONDS_MAX + 1):
            with self.assertRaises(ValueError):
                hv_traffic.curl_command('172.20.1.2', [], 80, '/', seconds)

    def test_nothing_is_asked_once_the_run_is_over(self):
        run = hv_traffic.Run.__new__(hv_traffic.Run)
        run.address = '172.20.1.2'
        run.process = mock.Mock(poll=lambda: 0)
        with mock.patch.object(hv_traffic.subprocess, 'run') as ran, \
                self.assertRaises(SystemExit):
            run.curl()
        ran.assert_not_called()


class Results(unittest.TestCase):
    def run_with(self, stdout, counted=(0, 0)):
        stats = iter({'bulk.discard_bytes': n} for n in counted)
        return mock.Mock(curl=lambda *a, **k: mock.Mock(stdout=stdout),
                         stats=lambda: next(stats))

    def result(self, what, *args):
        results = {}
        with mock.patch.object(hv_traffic.time, 'sleep'), \
                contextlib.redirect_stdout(io.StringIO()):
            what(*args, results)
        return results

    def test_chargen_is_compared_byte_for_byte(self):
        body = hv_traffic.pattern(10000)
        self.assertTrue(body.startswith(b' !"#'))
        self.assertEqual(body[74:77], b'!"#')
        for sent, right in ((body, True), (body[:5000] + b'?' + body[5001:], False),
                            (b'', False)):
            self.assertEqual(self.result(hv_traffic.chargen, self.run_with(sent), 1),
                             {'chargen': right})

    def test_discard_is_right_when_the_image_counted_what_was_sent(self):
        for counted, right in (((5, 105), True), ((5, 104), False), ((5, 5), False)):
            self.assertEqual(
                self.result(hv_traffic.discard, self.run_with(b'100', counted), 90, 1),
                {'discard': right})

    def test_the_echo_is_compared_byte_for_byte_and_asked_of_the_runs_address(self):
        # A stand-in for relay.cpp's program and the image behind it, which gives back what it
        # gets, changed; it ends at once if more is on its way than may be.
        stand_in = '''
import os, sys
change, ahead = sys.argv[1], int(sys.argv[2])
assert sys.argv[3:] == ['9', 'tcp', '172.20.1.2', '7']
first = True
while part := os.read(0, 1 << 20):
    if len(part) > ahead or change == 'nothing':
        sys.exit()
    if first and change == 'altered':
        part = bytes([part[0] ^ 1]) + part[1:]
    if first and change == 'short':
        part = part[1:]
    first = False
    while part:
        part = part[os.write(1, part):]
'''
        start = subprocess.Popen
        for change, right in (('none', True), ('altered', False), ('short', False),
                              ('nothing', False)):
            def program(command, change=change, **how):
                return start([sys.executable, '-c', stand_in, change,
                              str(hv_traffic.ECHO_AHEAD), *command[1:]], **how)
            with mock.patch.object(hv_traffic.subprocess, 'Popen', program), \
                    mock.patch.object(hv_traffic.relay, 'WINDOWS', '/'):
                self.assertEqual(self.result(hv_traffic.echo, mock.Mock(address='172.20.1.2'),
                                             'relay', 3 << 20, 9), {'echo': right}, change)

    def test_requests_need_each_greeting_and_each_200(self):
        good = (hv_traffic.GREETING + '200\n').encode()
        for body, right in ((good * 3, True), (good * 2, False),
                            (good * 2 + hv_traffic.GREETING.encode() + b'503\n', False)):
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertIs(hv_traffic.requests(self.run_with(body), 3, 'x'), right)

    def test_pages_asks_for_pages_alone_and_shows_the_console_and_what_was_wrong(self):
        for wrong, status in (('', 0), ('a connection each', 1)):
            run = mock.Mock()
            run.wait.return_value = True
            run.console.return_value = 'address 172.20.1.2 at 1 s\n'
            run.stats.return_value = {}
            run.process.communicate.return_value = ('the console of it\n', None)
            out = io.StringIO()
            with mock.patch.object(hv_traffic, 'Run', return_value=run), \
                    mock.patch.object(hv_traffic, 'requests',
                                      side_effect=lambda r, n, what, *o, bad=wrong: what != bad), \
                    contextlib.redirect_stdout(out):
                self.assertEqual(hv_traffic.main(['x.vhdx', 'pages']), status)
            self.assertIn('--- the run\nthe console of it\n', out.getvalue())
            run.curl.assert_not_called()


if __name__ == '__main__':
    unittest.main()
