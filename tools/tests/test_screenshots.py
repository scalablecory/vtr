"""tools/screenshots/screenshots.py: the traffic driver, the traffic itself, the
captions, the build note, the page's rendering and crop, and the refusal without an
optimizer, on fixtures (no QEMU run). Mutations: tools/tests/screenshots_mutations.json."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest import mock

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'screenshots.py'
_SPEC = importlib.util.spec_from_file_location('vtr_screenshots', _PATH)
shots = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(shots)
png = shots.png

TRAFFIC = [
    ('h1', ('GET', '/', None, 200, None)),
    ('h2', [('GET', '/a', None, 200, None), ('POST', '/b', {'n': 1}, 201, None)]),
    ('h1', ('GET', '/fail', None, 500, 'fail.html')),
    ('h3', [('GET', '/c', None, 200, None), ('GET', '/d', None, 404, None)]),
]


class Recorder:
    """Fake clients answering each request with the status it wants, unless told."""

    def __init__(self, traffic, wrong=None):
        self.wanted = {}
        for _, what in traffic:
            for request in (what if isinstance(what, list) else [what]):
                self.wanted[request[1]] = request[3]
        self.wrong = wrong or {}
        self.calls = []

    def status(self, path):
        return self.wrong.get(path, self.wanted[path])

    def h1(self, method, path, body):
        self.calls.append(('h1', method, path, body))
        return self.status(path), 'body of ' + path

    def h2(self, batch):
        self.calls.append(('h2', batch))
        return [self.status(path) for _, path, _ in batch]

    def h3(self, batch):
        self.calls.append(('h3', batch))
        return [self.status(path) for _, path, _ in batch]


class DriveTest(unittest.TestCase):
    # Two servers' query start lines, as the plain console shows them (event_log.hpp).
    QUERIES = ('~20:04:19.07 I ntp  > #9 query 192.0.2.10\n'
               '~20:04:19.07 I ntp  > #10 query 198.51.100.7\n'
               '~20:04:21.07 I ntp  > #13 query 192.0.2.10\n')

    def test_a_live_capture_with_one_server_queried_is_refused(self):
        args = SimpleNamespace(live_ntp=False, lan_tap=None, live_net=True)
        one = '\n'.join(line for line in self.QUERIES.split('\n') if '192.0.2.10' in line)
        with mock.patch.object(shots, 'drive_together', return_value={}), \
                mock.patch.object(shots, 'HeldStream'), \
                mock.patch.object(shots, 'Http1'), \
                mock.patch.object(shots, 'wait_for'), \
                mock.patch.object(shots.lab, 'plain', return_value=one):
            with self.assertRaisesRegex(RuntimeError, 'distinct servers'):
                shots.drive_before_ensemble(None, args, '192.0.2.1',
                                            SimpleNamespace(requests=None),
                                            SimpleNamespace(requests=None))

    def test_http_is_driven_before_live_ensemble_waits(self):
        events = []

        # The recorder's pacing as each step runs: the traffic's, then the settling's.
        recorder = SimpleNamespace(interval=0.75)

        def drive(traffic, request, h2, h3):
            events.append('http' if recorder.interval == 0.25 else 'http paced wrong')
            request('GET', '/', None)
            return {'body': 'ok'}

        def wait(*args):
            events.append('ensemble' if recorder.interval == 4 else 'ensemble paced wrong')

        client = SimpleNamespace(request=lambda *args: (200, 'ok'))
        args = SimpleNamespace(live_ntp=True, lan_tap=None, live_net=False, interval=0.25,
                               boot_interval=0.75, settle_interval=4)

        @contextlib.contextmanager
        def held(addr, path, port):
            events.append('open %s:%d%s' % (addr, port, path))
            yield
            events.append('close')

        with mock.patch.object(shots, 'drive', side_effect=drive), \
                mock.patch.object(shots, 'HeldStream', side_effect=held), \
                mock.patch.object(shots, 'Http1', return_value=client) as http1, \
                mock.patch.object(shots, 'wait_for', side_effect=wait), \
                mock.patch.object(shots.lab, 'plain', return_value=self.QUERIES):
            kept, started, responded, finished, requested = shots.drive_before_ensemble(
                None, args, '192.0.2.1', SimpleNamespace(requests=None),
                SimpleNamespace(requests=None), 18080, recorder,
                lambda: events.append('traffic done'))
        # The live log's stream is open through the traffic, a second one through its
        # second half, both closed before the traffic is done and the waits; each half drives
        # three clients, all at the port given (a live-net forward).
        http1.assert_called_once_with('192.0.2.1', 18080)
        held_open = 'open 192.0.2.1:18080/log'
        self.assertEqual(events, [held_open, 'http', 'http', 'http', held_open, 'http',
                                  'http', 'http', 'close', 'close', 'traffic done', 'ensemble',
                                  'ensemble'])
        self.assertEqual(kept, {'body': 'ok'})
        self.assertGreaterEqual(responded, started)
        self.assertGreaterEqual(requested, started)
        self.assertGreaterEqual(responded, requested)
        self.assertGreaterEqual(finished, responded)

    class Connection:
        """A stand-in http.client connection answering STATUS."""

        def __init__(self, status, seen):
            self.status, self.seen = status, seen

        def __call__(self, addr, port, timeout):
            self.seen.append(('connect', addr) if port == 80 else ('connect', addr, port))
            return self

        def request(self, method, path, headers):
            self.seen.append((method, path, headers['Accept']))

        def getresponse(self):
            return SimpleNamespace(status=self.status)

        def close(self):
            self.seen.append('close')

    def test_the_three_clients_run_at_once_each_in_its_order(self):
        # Each client waits at a barrier of three: run one after another, the first waits
        # alone and its wait ends in BrokenBarrierError.
        together = threading.Barrier(3, timeout=5)
        seen = []

        def drive(steps, h1, h2, h3):
            together.wait()
            seen.append([kind for kind, _ in steps])
            return {steps[0][0]: len(steps)}

        with mock.patch.object(shots, 'drive', side_effect=drive):
            kept = shots.drive_together(TRAFFIC, None, None, None)
        self.assertEqual(sorted(seen), sorted([[k] * sum(1 for s in TRAFFIC if s[0] == k)
                                               for k in ('h1', 'h2', 'h3')]))
        self.assertEqual(kept, {k: sum(1 for s in TRAFFIC if s[0] == k)
                                for k in ('h1', 'h2', 'h3')})

    def test_a_client_that_fails_is_raised_after_the_others_end(self):
        ended = []

        def drive(steps, h1, h2, h3):
            if steps[0][0] == 'h2':
                raise RuntimeError('h2 GET /x: 500, wanted 200')
            time.sleep(0.05)
            ended.append(steps[0][0])
            return {}

        with mock.patch.object(shots, 'drive', side_effect=drive):
            with self.assertRaisesRegex(RuntimeError, 'h2 GET /x'):
                shots.drive_together(TRAFFIC, None, None, None)
        self.assertEqual(sorted(ended), ['h1', 'h3'])

    def test_the_lab_link_is_delayed_by_netem(self):
        words = []
        shots.delay_link(lambda *cmd: words.append(cmd))
        self.assertEqual(words, [('tc', 'qdisc', 'add', 'dev', 'tap0', 'root', 'netem',
                                  'delay', '%dms' % shots.LAB_DELAY_MS)])
        self.assertGreaterEqual(shots.LAB_DELAY_MS, 100)

    def test_a_held_stream_is_open_inside_the_with_and_closed_after(self):
        seen = []
        with shots.HeldStream('192.0.2.1', '/log', self.Connection(200, seen)):
            self.assertEqual(seen, [('connect', '192.0.2.1'),
                                    ('GET', '/log', 'text/event-stream')])
        self.assertEqual(seen[-1], 'close')

    def test_a_held_stream_goes_to_the_port_given(self):
        seen = []
        with shots.HeldStream('127.0.0.1', '/log', self.Connection(200, seen), port=18080):
            self.assertEqual(seen[0], ('connect', '127.0.0.1', 18080))

    def test_a_held_stream_refused_is_an_error_and_closed(self):
        seen = []
        with self.assertRaises(RuntimeError):
            with shots.HeldStream('192.0.2.1', '/log', self.Connection(404, seen)):
                seen.append('inside')
        self.assertNotIn('inside', seen)
        self.assertEqual(seen[-1], 'close')

    def test_steps_run_in_order_and_h2_requests_go_as_one_batch(self):
        fake = Recorder(TRAFFIC)
        pauses = []
        shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: pauses.append(1))
        self.assertEqual(fake.calls, [
            ('h1', 'GET', '/', None),
            ('h2', [('GET', '/a', None), ('POST', '/b', {'n': 1})]),
            ('h1', 'GET', '/fail', None),
            ('h3', [('GET', '/c', None), ('GET', '/d', None)])])
        self.assertEqual(len(pauses), 4)

    def test_the_bodies_asked_for_are_kept(self):
        fake = Recorder(TRAFFIC)
        kept = shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: None)
        self.assertEqual(kept, {'fail.html': 'body of /fail'})

    def test_requests_over_tls_and_a_held_stream_go_to_their_own_clients(self):
        steps = [('h1', ('GET', '/', None, 200, None)),
                 ('h1s', ('GET', '/s', None, 200, 'kept')), ('hold', '/log')]
        fake, held = Recorder(steps[:2]), []
        kept = shots.drive(
            steps, fake.h1, None, None, lambda: held.append('pause'),
            lambda method, path, body: (fake.status(path), 'over TLS'), held.append)
        self.assertEqual(fake.calls, [('h1', 'GET', '/', None)])
        self.assertEqual(kept, {'kept': 'over TLS'})
        self.assertEqual(held, ['pause', 'pause', '/log', 'pause'])
        with self.assertRaisesRegex(RuntimeError, 'h1s GET /s: 500, wanted 200'):
            shots.drive(steps, fake.h1, None, None, lambda: None, lambda *_: (500, ''), None)

    def test_a_wrong_h1_status_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/': 503})
        with self.assertRaisesRegex(RuntimeError, r"h1 GET /: 503, wanted 200"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: None)
        self.assertEqual(len(fake.calls), 1)

    def test_a_wrong_status_in_an_h2_batch_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/b': 400})
        with self.assertRaisesRegex(RuntimeError, r"h2 POST /b: 400, wanted 201"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: None)

    def test_an_undecoded_h2_status_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/a': None})
        with self.assertRaisesRegex(RuntimeError, r"h2 GET /a: None"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: None)

    def test_a_wrong_status_in_an_h3_batch_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/d': 200})
        with self.assertRaisesRegex(RuntimeError, r"h3 GET /d: 200, wanted 404"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, fake.h3, pause=lambda: None)


class TlsTest(unittest.TestCase):
    """tls_socket and the clients on it, with the sockets and ssl's context faked."""

    def setUp(self):
        self.sock = mock.Mock()
        self.sock.getpeercert.return_value = b'der'
        self.sock.selected_alpn_protocol.side_effect = lambda: self.chosen
        self.context = mock.Mock()
        self.context.wrap_socket.return_value = self.sock
        for name, value in (('SSLContext', mock.Mock(return_value=self.context)),):
            patch = mock.patch.object(shots.clients.ssl, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        patch = mock.patch.object(shots.clients.socket, 'create_connection')
        self.connect = patch.start()
        self.addCleanup(patch.stop)

    def test_http1_over_tls_offers_only_its_own_protocol(self):
        self.chosen = 'http/1.1'
        client = shots.Https1('127.0.0.1', 'w', lambda der: 'w' if der == b'der' else 'x', 18443)
        self.connect.assert_not_called()
        self.sock.makefile.side_effect = lambda *_, **__: io.BytesIO(
            b'HTTP/1.1 201 Created\r\nContent-Length: 2\r\n\r\nok')
        for _ in range(2):
            self.assertEqual(client.request('POST', '/items', {'name': 'x'}), (201, 'ok'))
        self.connect.assert_called_once_with(('127.0.0.1', 18443), timeout=20)
        self.context.set_alpn_protocols.assert_called_once_with(['http/1.1'])
        self.assertIn(b'POST /items HTTP/1.1\r\n',
                      b''.join(call.args[0] for call in self.sock.sendall.call_args_list))
        client.close()
        self.sock.close.assert_called_once_with()

    def test_another_certificate_or_protocol_is_refused_and_closed(self):
        for chosen, seen, why in (('h2', 'w', "ALPN chose 'h2', not http/1.1"),
                                  (None, 'w', 'ALPN chose None'),
                                  ('http/1.1', 'other', 'the certificate is other')):
            with self.subTest(why):
                self.chosen = chosen
                self.sock.close.reset_mock()
                with self.assertRaisesRegex(RuntimeError, why):
                    shots.Https1('192.0.2.1', 'w', lambda der: seen).request('GET', '/', None)
                self.sock.close.assert_called_once_with()

    def test_a_held_http2_stream_stays_open_until_close(self):
        self.chosen = 'h2'
        h2 = shots.clients.h2
        for block, refused in ((b'\x88', False), (b'\x8d', True)):  # 200, 404
            self.sock.close.reset_mock()
            self.sock.sendall.reset_mock()
            self.sock.recv.side_effect = [h2.frame(h2.HEADERS, h2.END_HEADERS, 1, block)]
            client = shots.Http2('192.0.2.1', 'w', lambda der: 'w')
            client.close()  # not opened: nothing to close
            if refused:
                with self.assertRaisesRegex(RuntimeError, 'h2 GET /log: 404'):
                    client.hold('/log')
            else:
                client.hold('/log')
            self.sock.close.assert_not_called()
            self.assertIn(b'text/event-stream', self.sock.sendall.call_args.args[0])
            client.close()
            self.sock.close.assert_called_once_with()


class Http2Test(unittest.TestCase):
    def test_the_connection_goes_to_the_port_given(self):
        asked = []

        def connect(where, timeout):
            asked.append(where)
            raise ConnectionRefusedError()
        client = shots.Http2('127.0.0.1', 'w', lambda der: 'w', 18443)
        with mock.patch.object(shots.clients.socket, 'create_connection', side_effect=connect), \
                self.assertRaises(ConnectionRefusedError):
            client.requests([('GET', '/a', None)])
        self.assertEqual(asked, [('127.0.0.1', 18443)])


class Http3Test(unittest.TestCase):
    """Http3 over a stand-in for h3_fetch.fetch."""

    @staticmethod
    def client(answers=None, why=None, **port):
        calls = []

        def fetch(interpreter, host, port, pin, paths):
            calls.append((interpreter, host, port, pin, list(paths)))
            if why:
                return None, why
            return {p: (answers[p.partition('|')[0]], 10, 'd') for p in paths}, None
        return shots.Http3('192.0.2.7', 'PIN', '/py', fetch, **port), calls

    def test_a_batch_is_one_fetch_asking_json_with_the_pin(self):
        client, calls = self.client({'/a': 200, '/b': 404})
        self.assertEqual(client.requests([('GET', '/a', None), ('GET', '/b', None)]),
                         [200, 404])
        self.assertEqual(calls, [('/py', '192.0.2.7', 443, 'PIN',
                                  ['/a|application/json', '/b|application/json'])])

    def test_a_batch_goes_to_the_port_given(self):
        client, calls = self.client({'/a': 200}, port=18443)
        client.requests([('GET', '/a', None)])
        self.assertEqual(calls[0][2], 18443)

    def test_a_failed_connection_stops_the_run(self):
        client, _ = self.client(why='close 0 TimeoutError')
        with self.assertRaisesRegex(RuntimeError, r'^h3: close 0 TimeoutError$'):
            client.requests([('GET', '/a', None)])

    def test_only_gets_without_a_body_on_distinct_paths_are_sent(self):
        client, calls = self.client({'/a': 200})
        for batch in ([('POST', '/a', None)], [('GET', '/a', {'n': 1})],
                      [('GET', '/a', None), ('GET', '/a', None)]):
            with self.assertRaises(RuntimeError):
                client.requests(batch)
        self.assertEqual(calls, [])


class TrafficTest(unittest.TestCase):
    """What the README's console picture must show, held by the traffic itself."""

    def requests(self, kind):
        return [r for k, what in shots.TRAFFIC if k == kind
                for r in (what if k != 'h1' else [what])]

    def test_the_versions_alternate(self):
        kinds = [kind for kind, _ in shots.TRAFFIC]
        self.assertTrue(all(a != b for a, b in zip(kinds, kinds[1:])), kinds)

    def test_no_http2_request_asks_json_of_the_index(self):
        # Http2 asks every route for JSON: `/` answers only text or HTML, so 406.
        self.assertEqual([r for r in self.requests('h2') if r[1] == '/'], [])

    def test_http2_sends_several_requests_at_once(self):
        self.assertTrue(any(k == 'h2' and len(what) >= 2 for k, what in shots.TRAFFIC))

    def test_both_versions_post_json_and_one_is_refused(self):
        for kind in ('h1', 'h2'):
            self.assertIn(201, [r[3] for r in self.requests(kind) if r[0] == 'POST'])
        self.assertIn(400, [r[3] for r in self.requests('h1')])

    def test_the_failing_routes_are_kept_for_the_pages(self):
        kept = {r[1]: r[4] for r in self.requests('h1') if r[4]}
        self.assertEqual(kept, {'/fail': 'fail.html', '/fail/plain': 'fail-plain.html'})
        pages = [source for _, source, _ in shots.SHOTS if source.endswith('.html')]
        self.assertEqual(sorted(pages), sorted(kept.values()))

    def test_http3_sends_gets_at_once_on_distinct_paths(self):
        steps = [what for k, what in shots.TRAFFIC if k == 'h3']
        self.assertGreaterEqual(len(steps), 2)
        self.assertTrue(any(len(what) >= 2 for what in steps))
        for what in steps:
            self.assertEqual([r for r in what if r[0] != 'GET' or r[2] is not None], [])
            self.assertEqual(len({r[1] for r in what}), len(what))
            self.assertEqual([r for r in what if r[1] == '/'], [])

    def test_there_is_a_404(self):
        self.assertIn(404, [r[3] for r in self.requests('h1') + self.requests('h2')])


class ArgsTest(unittest.TestCase):
    def test_real_network_modes_are_explicit_and_exclusive(self):
        args = shots.parse_args([])
        self.assertFalse(args.live_ntp)
        self.assertIsNone(args.lan_tap)
        self.assertFalse(args.live_net)
        self.assertFalse(shots.live(args))
        self.assertTrue(shots.parse_args(['--live-ntp']).live_ntp)
        self.assertEqual(shots.parse_args(['--lan-tap', 'tap-lan']).lan_tap, 'tap-lan')
        self.assertTrue(shots.parse_args(['--live-net']).live_net)
        for argv in (['--live-ntp'], ['--lan-tap', 't'], ['--live-net']):
            self.assertTrue(shots.live(shots.parse_args(argv)), argv)
        for argv in (['--live-ntp', '--lan-tap', 'tap-lan'], ['--live-net', '--live-ntp'],
                     ['--live-net', '--lan-tap', 'tap-lan']):
            with mock.patch('sys.stderr', io.StringIO()), self.assertRaises(SystemExit):
                shots.parse_args(argv)

    def test_the_frames_are_paced_by_phase(self):
        args = shots.parse_args([])
        self.assertEqual([shots.pacing(args, p) for p in ('boot', 'traffic', 'settle')],
                         [1.0, 0.33, 5.0])
        args = shots.parse_args(['--boot-interval', '1', '--interval', '0.5',
                                 '--settle-interval', '8'])
        self.assertEqual([shots.pacing(args, p) for p in ('boot', 'traffic', 'settle')],
                         [1.0, 0.5, 8.0])

    def test_the_display_size(self):
        self.assertEqual(shots.parse_args([]).display, (1280, 800))
        self.assertEqual(shots.parse_args(['--display', '640x400']).display, (640, 400))

    def test_a_bad_display_size_is_refused(self):
        for text in ('800', '63x480', '800x4097', 'axb'):
            with mock.patch('sys.stderr', io.StringIO()), self.assertRaises(SystemExit):
                shots.parse_args(['--display', text])

    def test_the_smallest_and_largest_sizes_are_taken(self):
        self.assertEqual(shots.parse_size('64x4096'), (64, 4096))


class AioquicTest(unittest.TestCase):
    """aioquic's Python is needed only for traffic with HTTP/3 steps."""

    def test_traffic_without_http3_needs_no_aioquic(self):
        asked = []
        found = shots.http3_interpreter([TRAFFIC[0], TRAFFIC[1]],
                                        find=lambda: asked.append(1))
        self.assertIsNone(found)
        self.assertEqual(asked, [])  # not even looked for

    def test_traffic_with_http3_is_refused_without_aioquic(self):
        with self.assertRaises(RuntimeError) as caught:
            shots.http3_interpreter(TRAFFIC, find=lambda: None)
        self.assertIn('no aioquic Python', str(caught.exception))

    def test_traffic_with_http3_runs_with_the_one_found(self):
        self.assertEqual(shots.http3_interpreter(TRAFFIC, find=lambda: '/x/python'),
                         '/x/python')


class FixtureLabTest(unittest.TestCase):
    def test_both_ntp_names_resolve_to_distinct_lab_addresses(self):
        records = shots.fixture_dns_records()
        self.assertEqual(records, ['--host-record=pool.ntp.org,' + shots.lab.HOST_ADDR,
                                   '--host-record=time.home.arpa,' + shots.LOCAL_NTP_ADDR])
        self.assertNotEqual(shots.LOCAL_NTP_ADDR, shots.lab.HOST_ADDR)

    def test_the_local_address_is_on_the_lab_net_outside_the_lease_range(self):
        last = int(shots.LOCAL_NTP_ADDR.rsplit('.', 1)[1])
        self.assertTrue(shots.LOCAL_NTP_ADDR.startswith('192.168.100.'))
        self.assertFalse(50 <= last <= 99)  # netns.Dnsmasq's range


class CaptionsTest(unittest.TestCase):
    def test_each_picture_is_named_with_its_size_and_caption(self):
        text = shots.captions(shots.SHOTS, 'commit abc', (640, 480), 760, '2026-12-15',
                              {name: 1000 + i for i, (name, _, _) in enumerate(shots.SHOTS)},
                              'the load')
        lab = shots.live_net.network('fixture', shots.LAB_DELAY_MS)
        for i, (name, _, caption) in enumerate(shots.SHOTS):
            self.assertIn('- `%s` (%d bytes): %s\n' % (
                name, 1000 + i, caption.replace('{network}', lab)), text)
        self.assertIn('about %d ms' % shots.LAB_DELAY_MS, text)
        self.assertIn('on 2026-12-15, from hello_web on kvm-x86_64 built at commit abc: the '
                      'display at 640x480 under QEMU, the error pages in a headless browser '
                      '760 pixels wide; the load.', text)
        self.assertTrue(text.startswith('# hello-web screenshots\n'))

    def test_a_live_net_caption_says_the_network_was_live_with_no_delay(self):
        text = shots.captions(shots.SHOTS, 'c', (640, 480), 760, 'd',
                              {name: 1 for name, _, _ in shots.SHOTS}, 'l', 'live-net')
        self.assertIn('still open in the last frame. Taken on a live network,', text)
        # The website's check of the recording (examples/website/make_site.py).
        self.assertIn('no delay added', text)
        self.assertNotIn('ms, as a client a wide-area hop away', text)
        self.assertNotIn('{network}', text)

    def test_the_start_says_whether_the_lock_was_held_and_the_load(self):
        self.assertEqual(shots.start_note(True, 0.4251),
                         'under the measurement lock, the 1-minute load 0.43 at the start')
        self.assertEqual(shots.start_note(False, 3.5),
                         'a draft without the measurement lock, the 1-minute load 3.50 at the '
                         'start')


class BuildNoteTest(unittest.TestCase):
    @staticmethod
    def git(head, status):
        def run(command, **_):
            out = head if 'rev-parse' in command else status
            return subprocess.CompletedProcess(command, 0, out, '')
        return run

    def test_a_clean_tree_is_its_commit(self):
        self.assertEqual(shots.build_note(self.git('abc123\n', '')), 'commit abc123')

    def test_changes_are_said(self):
        self.assertEqual(shots.build_note(self.git('abc123\n', ' M hello.cpp\n')),
                         'commit abc123 with uncommitted changes')

    def test_the_docs_themselves_do_not_count(self):
        seen = []
        shots.build_note(lambda command, **_: seen.append(command) or
                         subprocess.CompletedProcess(command, 0, '', ''))
        self.assertIn(':!examples/hello-web/docs', seen[1])


class RenderTest(unittest.TestCase):
    def test_the_page_is_cropped_to_its_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            asked = []

            def run(command, **_):
                asked.append(command)
                rgb = bytearray(b'\xff' * (60 * 3000 * 3))
                for x in range(10, 20):
                    rgb[(40 * 60 + x) * 3:(40 * 60 + x) * 3 + 3] = b'\x00\x00\x00'
                png.write_png(command[1], 60, 3000, bytes(rgb))
                return subprocess.CompletedProcess(command, 0, '', '')

            out = os.path.join(tmp, 'p.png')
            got = shots.render_page(lambda html, shot, w, h: ['browser', shot, html, w, h],
                                    '/x/page.html', out, 60, run=run)
            self.assertEqual(asked[0][2:], ['/x/page.html', 60, 3000])
            # Columns 10 to 19 and row 40, 12 around: from the left edge to column 31.
            self.assertEqual(got[:2], (32, 25))
            self.assertFalse(os.path.exists(out + '.browser.png'))

    def test_a_browser_that_fails_is_reported(self):
        def run(command, **_):
            return subprocess.CompletedProcess(command, 1, '', 'no display')
        with self.assertRaisesRegex(RuntimeError, 'did not render /x/p.html: no display'):
            shots.render_page(lambda *a: ['b'], '/x/p.html', '/nonexistent/o.png', 60, run=run)


class AnimationTest(unittest.TestCase):
    def test_background_convergence_resumes_boot_rate_after_traffic(self):
        self.assertEqual(shots.frame_speeds([9, 10, 11, 12, 13], 10, 12),
                         [4, 2, 2, 4, 4, 2])

    def test_the_finale_plays_as_the_traffic_does(self):
        self.assertEqual(shots.frame_speeds([9, 10, 11, 12, 13, 14], 10, 11, 13),
                         [4, 2, 4, 4, 2, 2, 2])

    def test_each_frame_lasts_until_the_next_and_the_last_holds(self):
        self.assertEqual(shots.frame_delays([10.0, 10.25, 10.75], 11.0, 500, [1, 1, 1, 1]),
                         [25, 50, 25, 500])

    def test_each_frame_plays_at_its_own_speed(self):
        self.assertEqual(shots.frame_delays([10.0, 11.0, 11.5], 12.5, 250, [4, 2, 2, 2]),
                         [25, 25, 50, 250])

    def test_the_boot_plays_at_4x_and_the_traffic_at_2x(self):
        self.assertEqual((shots.BOOT_SPEED, shots.PLAYBACK_SPEED), (4, 2))
        # A frame taken at the traffic's start is the traffic's.
        self.assertEqual(shots.frame_speeds([1.0, 2.0, 3.0, 4.0], 3.0), [4, 4, 2, 2, 2])

    def test_no_frame_is_shorter_than_a_centisecond(self):
        self.assertEqual(shots.frame_delays([1.0, 1.001], 1.002, 300, [2, 2, 2]), [1, 1, 300])

    def test_a_wait_is_capped_in_the_run_s_time_at_its_speed(self):
        a, b = (1, 1, b'\x00\x00\x00'), (1, 1, b'\xff\x00\x00')
        # Boot frames (4x): a 3 s wait plays 1 s / 4; traffic frames (2x): 1 s / 2.
        _, frames = shots.animation_frames([a, a, a, a, b, b, b, b],
                                           [25] * 8, [4] * 4 + [2] * 4, 300)
        self.assertEqual([d for _, d in frames], [25, 300])
        _, frames = shots.animation_frames([a, a, a, b, b, b, a],
                                           [25] * 7, [4] * 3 + [2] * 4, 300)
        self.assertEqual([d for _, d in frames], [25, 50, 300])

    def test_the_last_frame_holds_even_when_the_screen_did_not_change(self):
        a, b = (1, 1, b'\x00\x00\x00'), (1, 1, b'\xff\x00\x00')
        _, frames = shots.animation_frames([a, b, b], [10, 10, 300], [2, 2, 2], 300)
        self.assertEqual([d for _, d in frames], [10, 300])

    def test_the_recorder_dumps_at_its_interval_until_stopped(self):
        dumped = []
        with tempfile.TemporaryDirectory() as tmp:
            recorder = shots.Recorder(dumped.append, tmp, 0.05)
            recorder.start()
            while len(dumped) < 3:
                time.sleep(0.01)
            recorder.stop()
            count = len(dumped)
            time.sleep(0.12)
            self.assertEqual(len(dumped), count)  # nothing after the stop
            self.assertEqual([p for _, p in recorder.frames], dumped)
            self.assertEqual(dumped[:3], [os.path.join(tmp, 'frame-%04d.ppm' % i)
                                          for i in range(3)])
            gaps = [b - a for (a, _), (b, _) in zip(recorder.frames, recorder.frames[1:])]
            self.assertTrue(all(0.04 < gap < 0.5 for gap in gaps), gaps)

    def waiting(self):
        """A recorder that took its first frame and waits 8 s for the next, and its frames as
        a semaphore."""
        taken = threading.Semaphore(0)
        recorder = shots.Recorder(lambda path: taken.release(), '/tmp', 8)
        recorder.start()
        self.addCleanup(recorder.stop)
        self.assertTrue(taken.acquire(timeout=20))
        return recorder, taken

    def test_a_new_pace_ends_the_wait_before_it(self):
        recorder, taken = self.waiting()
        recorder.pace(0.01)
        for _ in range(3):  # at once, and then every 0.01 s
            self.assertTrue(taken.acquire(timeout=5))

    def test_a_stop_ends_the_wait_before_it(self):
        recorder, _ = self.waiting()
        started = time.monotonic()
        recorder.stop()
        self.assertLess(time.monotonic() - started, 5)

    def test_a_failed_screendump_stops_the_recorder_and_is_reported(self):
        def dump(path):
            raise OSError('the monitor went away')
        recorder = shots.Recorder(dump, '/tmp', 0.01)
        recorder.start()
        recorder.join(5)
        self.assertFalse(recorder.is_alive())
        with self.assertRaisesRegex(RuntimeError, 'a screendump failed: the monitor went away'):
            recorder.stop()

    def run_of(self, tmp, pictures):
        paths = []
        for i, (width, height, rgb) in enumerate(pictures):
            paths.append(os.path.join(tmp, '%d.ppm' % i))
            Path(paths[-1]).write_bytes(b'P6\n%d %d\n255\n' % (width, height) + rgb)
        return {'frames': [(i * 0.25, p) for i, p in enumerate(paths[:-1])],
                'end': len(paths) * 0.25, 'last': paths[-1], 'traffic': 0.0}

    def test_the_animation_is_written_from_the_frames_and_the_last_picture(self):
        black, red = b'\x00\x00\x00' * 4, b'\xff\x00\x00' + b'\x00\x00\x00' * 3
        with tempfile.TemporaryDirectory() as tmp:
            run = self.run_of(tmp, [(2, 2, black), (2, 2, red)])
            target = os.path.join(tmp, 'a.gif')
            size = shots.write_animation(run, target, log=lambda s: None)
            data = Path(target).read_bytes()
        self.assertEqual(size, len(data))
        self.assertTrue(data.startswith(b'GIF89a'))
        # Two frames, the second the last picture, held LAST_FRAME_CS.
        self.assertEqual(data.count(b'\x21\xf9\x04'), 2)
        self.assertIn(b'\x21\xf9\x04\x04' + shots.LAST_FRAME_CS.to_bytes(2, 'little'), data)

    def test_leading_firmware_pictures_are_left_out(self):
        def picture(colors, first=0):  # a row of `colors` pixels, each a color of its own
            return (colors, 1, b''.join(bytes([first + i, 0, 0]) for i in range(colors)))
        logo = picture(shots.GRID_MAX_COLORS + 1, first=100)  # a corner no other has
        text = picture(shots.GRID_MAX_COLORS)
        self.assertEqual(shots.firmware_frames([logo, logo, text, text]), 2)
        # The zoned display: many colors, its corner the last picture's.
        zoned = picture(shots.GRID_MAX_COLORS + 40)
        self.assertEqual(shots.firmware_frames([logo, zoned, zoned]), 1)
        self.assertEqual(shots.firmware_frames([text, logo]), 0)
        self.assertEqual(shots.firmware_frames([logo]), 0)  # never the last picture
        text_b = (text[0], 1, text[2][3:] + text[2][:3])  # the same colors, moved
        with tempfile.TemporaryDirectory() as tmp:
            run = self.run_of(tmp, [logo, text, text_b])
            target = os.path.join(tmp, 'a.gif')
            shots.write_animation(run, target, log=lambda s: None)
            data = Path(target).read_bytes()
        # The logo's picture is gone: its 17th color is not in the color table (2^(N+1)
        # entries, N the low bits of the screen descriptor's packed byte), and two frames.
        self.assertLessEqual(2 ** ((data[10] & 7) + 1), shots.GRID_MAX_COLORS)
        self.assertEqual(data.count(b'\x21\xf9\x04'), 2)

    def test_an_animation_over_the_limit_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(shots, 'MAX_GIF_BYTES', 10):
            run = self.run_of(tmp, [(2, 2, b'\x00' * 12)] * 2)
            with self.assertRaisesRegex(RuntimeError, 'over 10: take frames less often'):
                shots.write_animation(run, os.path.join(tmp, 'a.gif'), log=lambda s: None)
            self.assertFalse(os.path.exists(os.path.join(tmp, 'a.gif')))


class LiveNetBootTest(unittest.TestCase):
    """boot() under --live-net with QEMU, the console, the clients and the browser faked:
    where it reaches the guest, and the sources it needs in the final /ntp."""
    LAN = '192.168.7.20'
    FORWARDED = {('tcp', 80): 18080, ('tcp', 443): 18443, ('udp', 443): 18444}

    def boot(self, sources, shell='shell', own=()):
        args = SimpleNamespace(
            live_net=True, live_ntp=False, lan_tap=None, display=(64, 64), image='x.img',
            interval=1, boot_interval=2, settle_interval=3, dashboard_width=800,
            dashboard_wait=1,
            resolved={'pool.ntp.org': ['198.51.100.1'], 'time.home.arpa': [self.LAN]})
        body = json.dumps({'sources': sources}).encode()
        connections = []

        class Connection:
            def __init__(self, *where, timeout):
                connections.append(where)

            def request(self, *a, **kw):
                pass

            def getresponse(self):
                return SimpleNamespace(status=200, read=lambda: body)

            def close(self):
                pass
        lease = mock.Mock()
        lease.group.return_value = '10.0.2.15'
        moved = " I ntp  clock moved from the RTC's time to NTP's by 1.687 s\n"
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(shots.lab, 'boot_command', return_value=['q', '-netdev', 't']), \
                mock.patch.object(shots.qemu_run, 'output_file'), \
                mock.patch.object(shots.lab, 'output', return_value=''), \
                mock.patch.object(shots.lab, 'plain', return_value=moved), \
                mock.patch.object(shots.live_net, 'ports', return_value=self.FORWARDED), \
                mock.patch.object(shots.subprocess, 'Popen'), \
                mock.patch.object(shots, 'Recorder') as recorder, \
                mock.patch.object(shots, 'wait_for', return_value=lease), \
                mock.patch.object(shots.self_signed_check, 'identity', return_value=('f', 'p')), \
                mock.patch.object(shots, 'drive_before_ensemble',
                                  side_effect=self.traffic) as drive, \
                mock.patch.object(shots, 'held_dashboard', self.held), \
                mock.patch.object(shots.qemu_run, 'screendump_when_quiet') as quiet, \
                mock.patch.object(shots.cdp, 'Browser'), \
                mock.patch.object(shots, 'shoot_dashboard',
                                  side_effect=lambda *a: self.seen.append('dashboard') or
                                  b'png') as shoot, \
                mock.patch.object(shots.recording, 'finale', self.finale), \
                mock.patch.object(shots.recording, 'host_addresses', return_value=[*own]), \
                mock.patch.object(shots.http.client, 'HTTPConnection', Connection), \
                mock.patch('sys.stdout', io.StringIO()):
            quiet.side_effect = lambda *_: self.seen.append('picture') or True
            self.seen = []
            try:
                return shots.boot(args, tmp, shell, '/py')
            finally:
                self.drive, self.shoot, self.connections = drive, shoot, connections
                self.recorder = recorder

    @contextlib.contextmanager
    def finale(self, _, *clients_and_pause):
        self.clients = clients_and_pause[:-1]
        self.seen.append('open')
        yield
        self.seen.append('closed')

    @contextlib.contextmanager
    def held(self, shell, width, profile, url, timeout):
        self.seen.append(('held', shell, url))
        yield
        self.seen.append('released')

    failing_traffic = False

    def traffic(self, *args):
        self.seen.append('traffic')
        if self.failing_traffic:
            raise RuntimeError('the traffic failed')
        args[7]()  # traffic_done
        return {}, 1.0, 2.0, 3.0, 1.5

    def test_the_last_picture_is_taken_while_the_finales_connections_are_open(self):
        run = self.boot([source(self.LAN, 3), source('198.51.100.1', 2),
                         source('203.0.113.9', 1)])
        self.assertEqual(self.seen[3:6], ['open', 'picture', 'closed'])
        plain, secure, h2, h3 = self.clients
        self.assertEqual([type(client).__name__ for client in self.clients],
                         ['Http1', 'Https1', 'Http2', 'Http3'])
        self.assertEqual((h2.port, h3.port), (18443, 18444))
        self.assertIsNot(h2, self.drive.call_args.args[3])  # not the traffic's connection
        self.assertEqual(self.connections[:2], [('127.0.0.1', 18080), ('127.0.0.1', 18443)])
        self.recorder.return_value.pace.assert_called_once_with(1)  # the traffic's
        self.assertGreater(run['finale'], 0)

    def test_the_dashboard_is_held_open_through_the_traffic(self):
        # Open before the traffic, so its tagged requests are among the animation's rows;
        # released when the traffic is done (drive_before_ensemble's traffic_done), before
        # the settling, the finale and the dashboard's own picture.
        self.boot([source(self.LAN, 3), source('198.51.100.1', 2), source('203.0.113.9', 1)])
        self.assertEqual(self.seen, [('held', 'shell', 'http://127.0.0.1:18080/'), 'traffic',
                                     'released', 'open', 'picture', 'closed', 'dashboard'])

    def test_a_capture_that_fails_while_the_dashboard_is_held_releases_it(self):
        self.failing_traffic = True
        with self.assertRaisesRegex(RuntimeError, 'the traffic failed'):
            self.boot([source(self.LAN, 3), source('198.51.100.1', 2),
                       source('203.0.113.9', 1)])
        self.assertEqual(self.seen, [('held', 'shell', 'http://127.0.0.1:18080/'), 'traffic',
                                     'released'])

    def test_the_recording_alone_opens_no_browser(self):
        run = self.boot([source(self.LAN, 3), source('198.51.100.1', 2),
                         source('203.0.113.9', 1)], shell=None)
        self.assertNotIn('dashboard', run['kept'])
        self.shoot.assert_not_called()
        self.assertEqual(self.seen, ['traffic', 'open', 'picture', 'closed'])  # none held

    def test_a_public_address_of_this_machine_ends_the_capture(self):
        with self.assertRaisesRegex(RuntimeError, 'public address of this connection'):
            self.boot([source(self.LAN, 3), source('198.51.100.1', 2),
                       source('9.9.9.9', 1)], own=['9.9.9.9'])

    def test_the_guest_is_driven_and_asked_through_the_forwards(self):
        run = self.boot([source(self.LAN, 3), source('198.51.100.1', 2),
                         source('203.0.113.9', 1)])
        self.assertEqual(len(run['kept']['ntp']['sources']), 3)
        _, _, host, secure, quic, plain, paced, _ = self.drive.call_args.args
        # The boot's pacing first; the traffic's and the settling's are drive's.
        self.assertEqual(self.recorder.call_args.args[2], 2)
        self.assertIs(paced, self.recorder.return_value)
        self.assertEqual((host, plain, secure.port, quic.port),
                         ('127.0.0.1', 18080, 18443, 18444))
        self.assertEqual(self.shoot.call_args.args[1], 'http://127.0.0.1:18080/')
        self.assertEqual(self.connections[-1], ('127.0.0.1', 18080))

    def test_a_final_ntp_without_the_local_reply_is_refused(self):
        with self.assertRaisesRegex(RuntimeError, r'accepted time\.home\.arpa reply'):
            self.boot([source(self.LAN, 0), source('198.51.100.1', 2),
                       source('203.0.113.9', 1)])


def source(server, accepted):
    return {'server': server + ':123', 'state': 'combined', 'accepted': accepted}


class DisplayLineTest(unittest.TestCase):
    def test_the_display_line_is_kept_whole_once_it_has_ended(self):
        # The site reads the lanes, zones and code from it: a line cut short by the
        # serial's pace is not taken, a whole one is, without its end or the next line.
        line = 'display: 1280x800, zoned, scale 1, 4 lanes, zones 9:9|0, code 160'
        pattern = re.compile(shots.DISPLAY_SHOWN, re.MULTILINE)
        self.assertIsNone(pattern.search('boot\n' + line[:-4]))
        self.assertEqual(pattern.search('boot\n' + line + '\nnext\n').group(1), line)
        grid = 'display: 1280x800, 160 columns x 50 rows, scale 1'
        self.assertEqual(pattern.search(grid + '\n').group(1), grid)


class MainTest(unittest.TestCase):
    def test_no_aioquic_python_refuses_before_booting(self):
        args = SimpleNamespace(lan_tap=None, live_ntp=False, live_net=False, recording=False)
        with mock.patch.object(shots, 'browser', return_value='make'), \
                mock.patch.object(shots, 'headless_shell', return_value='shell'), \
                mock.patch.object(shots.h3_fetch, 'python', return_value=None), \
                mock.patch.object(shots.lab.netns, 'reexec_in_netns') as netns, \
                mock.patch.object(shots, 'boot') as boot:
            with self.assertRaisesRegex(RuntimeError, 'no aioquic Python'):
                shots.take(args, ('oxipng', 'x'))
        netns.assert_not_called()
        boot.assert_not_called()

    def test_the_recording_alone_needs_no_browser_and_writes_its_two_pictures(self):
        args = SimpleNamespace(lan_tap=None, live_ntp=False, live_net=True, recording=True)
        with mock.patch.object(shots, 'browser') as browser, \
                mock.patch.object(shots, 'headless_shell') as shell, \
                mock.patch.object(shots.h3_fetch, 'python', return_value='/py'), \
                mock.patch.object(shots, 'boot', side_effect=RuntimeError('booted')) as boot, \
                tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(shots.tempfile, 'mkdtemp', return_value=tmp), \
                mock.patch('sys.stdout', io.StringIO()):
            with self.assertRaisesRegex(RuntimeError, 'booted'):
                shots.take(args, ('oxipng', 'x'))
        self.assertIsNone(boot.call_args.args[2])
        browser.assert_not_called()
        shell.assert_not_called()
        self.assertEqual([name for name, _, _ in shots.shots_of(args)],
                         ['event-log.gif', 'event-log.png'])
        args.recording = False
        self.assertEqual(shots.shots_of(args), shots.SHOTS)

    def test_live_net_boots_once_with_no_lab(self):
        args = SimpleNamespace(lan_tap=None, live_ntp=False, live_net=True, recording=False)
        lab = shots.lab
        with mock.patch.object(shots, 'browser', return_value='make'), \
                mock.patch.object(shots, 'headless_shell', return_value='shell'), \
                mock.patch.object(shots.h3_fetch, 'python', return_value='/py'), \
                mock.patch.object(lab.netns, 'reexec_in_netns') as netns, \
                mock.patch.object(lab.netns, 'setup_tap') as tap, \
                mock.patch.object(lab.netns, 'Dnsmasq') as dnsmasq, \
                mock.patch.object(lab.netns, 'sh') as sh, \
                mock.patch.object(lab.ntp_peer, 'own_run_chrony') as mount, \
                mock.patch.object(lab.ntp_peer, 'Chronyd') as chronyd, \
                mock.patch.object(shots, 'delay_link') as delay, \
                mock.patch.object(shots, 'boot', return_value=None) as boot, \
                tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(shots.tempfile, 'mkdtemp', return_value=tmp), \
                mock.patch('sys.stdout', io.StringIO()):
            with self.assertRaisesRegex(RuntimeError, 'in each of 1 boots'):
                shots.take(args, ('oxipng', 'x'))
        self.assertEqual(boot.call_count, 1)
        for unused in (netns, tap, dnsmasq, sh, mount, chronyd, delay):
            unused.assert_not_called()

    def test_live_net_boots_on_the_user_mode_network_with_its_forwards(self):
        args = SimpleNamespace(lan_tap=None, live_ntp=False, live_net=True, display=(64, 64),
                               image='hello.img')
        forwarded = {('tcp', 80): 18080, ('tcp', 443): 18443, ('udp', 443): 18444}
        started = []

        class Booted(Exception):
            pass

        def popen(command, **kw):
            started.append(command)
            raise Booted()
        with mock.patch.object(shots.lab, 'boot_command',
                               return_value=['qemu', '-netdev', 'tap,id=n0', '-m', '256']), \
                mock.patch.object(shots.qemu_run, 'output_file'), \
                mock.patch.object(shots.live_net, 'ports', return_value=forwarded), \
                mock.patch.object(shots.subprocess, 'Popen', side_effect=popen):
            with self.assertRaises(Booted):
                shots.boot(args, '/tmp/x', 'shell', '/py')
        self.assertEqual(started, [['qemu', '-netdev', shots.live_net.netdev(forwarded),
                                    '-m', '256']])

    def test_live_net_refuses_before_building_when_a_name_does_not_resolve(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=('oxipng', 'x')), \
                mock.patch.object(shots.live_net, 'resolve',
                                  side_effect=RuntimeError('time.home.arpa (gone)')), \
                mock.patch.object(shots, 'take') as take, \
                mock.patch.object(shots, 'locked_run', return_value=0) as locked, \
                mock.patch.object(subprocess, 'run') as run:
            with self.assertRaisesRegex(SystemExit, r'time\.home\.arpa \(gone\)'):
                shots.main(['--live-net', '--out', tmp])
        for unused in (take, locked, run):
            unused.assert_not_called()

    def test_no_optimizer_refuses_before_anything_runs(self):
        # --out a temporary directory: a mutant that drops the refusal writes the captions
        # there, not over the checkout's docs/README.md; and the measurement lock faked, so
        # such a mutant does not wait on another run's lock.
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=None), \
                mock.patch.object(shots, 'take') as take, \
                mock.patch.object(shots, 'locked_run', return_value=0) as locked, \
                mock.patch.dict(os.environ, {}, clear=False), \
                mock.patch.object(subprocess, 'run') as run:
            os.environ.pop(shots.LOAD_ENV, None)
            with self.assertRaisesRegex(SystemExit, 'no PNG optimizer'):
                shots.main(['--no-build', '--out', tmp])
        take.assert_not_called()
        locked.assert_not_called()
        run.assert_not_called()

    def written(self, argv, load_env=None, load=1.25,
                taken=tuple(name for name, _, _ in shots.SHOTS)):
        """docs/README.md as main(ARGV) writes it, `take` faked (it says it wrote TAKEN),
        LOAD_ENV set to LOAD_ENV (unset when None) and the machine's load LOAD."""
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=('oxipng', 'x')), \
                mock.patch.object(shots, 'build_note', return_value='commit c'), \
                mock.patch.dict(os.environ, {}, clear=False), \
                mock.patch.object(shots.perf_lock, 'load', return_value=load), \
                mock.patch.object(shots, 'locked_run') as locked, \
                mock.patch.object(shots, 'take', return_value=dict.fromkeys(taken, 5)), \
                mock.patch('sys.stdout', io.StringIO()):
            os.environ.pop('VTR_SHOTS_BUILD', None)
            os.environ.pop(shots.LOAD_ENV, None)
            if load_env is not None:
                os.environ[shots.LOAD_ENV] = load_env
            shots.main(argv + ['--out', tmp])
            locked.assert_not_called()
            return Path(tmp, 'README.md').read_text()

    def test_the_captions_are_written_beside_the_pictures(self):
        text = self.written(['--no-build'], load_env='under the lock at 0.30')
        self.assertIn('built at commit c:', text)
        self.assertIn('- `event-log.png` (5 bytes)', text)

    def test_a_live_net_capture_says_where_it_was_taken(self):
        with mock.patch.object(shots.live_net, 'resolve', return_value={}):
            text = self.written(['--no-build', '--live-net'], load_env='under the lock at 0.30')
        self.assertIn('\nLive capture: the live network through QEMU\'s user-mode network', text)
        self.assertIn('`tools/screenshots/screenshots.py --live-net`.', text)
        self.assertIn('still open in the last frame. Taken on a live network,', text)

    def test_a_fixture_capture_says_no_live_network(self):
        text = self.written(['--no-build'], load_env='under the lock at 0.30')
        self.assertNotIn('Live capture', text)

    def test_the_run_under_the_lock_records_the_load_at_its_start_and_end(self):
        text = self.written(['--no-build'], load_env='under the lock at 0.30', load=0.9)
        self.assertIn('wide; under the lock at 0.30 and 0.90 at the end. Generated', text)

    def test_the_recording_alone_keeps_what_is_said_of_the_other_pictures(self):
        old = shots.captions(shots.SHOTS, 'commit a', (64, 64), 760, '2026-01-02',
                             {name: 1 for name, _, _ in shots.SHOTS}, 'l')
        with tempfile.TemporaryDirectory() as out, mock.patch.object(shots, 'OUT', out):
            Path(out, 'README.md').write_text(old)
            text = self.written(['--no-build', '--recording'], load_env='under the lock at 0.30',
                                taken=('event-log.gif', 'event-log.png'))
        self.assertIn('- `event-log.gif` (5 bytes)', text)
        self.assertNotIn('pixels wide; under the lock', text)
        for name in ('dashboard.png', 'error-page-fail.png', 'error-page-fail-plain.png'):
            line, = [line for line in old.split('\n') if line.startswith('- `%s`' % name)]
            self.assertIn('\n' + line + '\n', text)
        self.assertIn('\nNot of the run above: `error-page-fail.png`, `error-page-fail-plain.png`, '
                      '`dashboard.png`, taken on 2026-01-02, from hello_web', text)

    def test_a_draft_says_it_was_taken_without_the_lock(self):
        text = self.written(['--no-build', '--unlocked'], load=3.5)
        self.assertIn('wide; a draft without the measurement lock, the 1-minute load 3.50 at '
                      'the start and 3.50 at the end.', text)

    def test_without_the_lock_nothing_is_taken_here(self):
        # The run is the script again, under the lock: this process takes nothing.
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=('oxipng', 'x')), \
                mock.patch.object(shots, 'build_note', return_value='commit c'), \
                mock.patch.dict(os.environ, {}, clear=False), \
                mock.patch.object(shots, 'locked_run', return_value=0) as locked, \
                mock.patch.object(shots, 'take') as take:
            os.environ.pop(shots.LOAD_ENV, None)
            with self.assertRaises(SystemExit) as end:
                shots.main(['--no-build', '--out', tmp])
            self.assertFalse(os.path.exists(os.path.join(tmp, 'README.md')))
        self.assertEqual(end.exception.code, 0)
        locked.assert_called_once()
        take.assert_not_called()


class LockedRunTest(unittest.TestCase):
    """locked_run with the lock's measuring() faked: what it runs, and its refusal."""

    @staticmethod
    def measuring(busy):
        @contextlib.contextmanager
        def held(what, max_load, wait):
            if busy:
                raise shots.perf_lock.Busy('machine not quiet: load 4.00')
            yield {'load_start': 0.5}
        return held

    def test_the_script_runs_again_under_the_lock_without_a_build(self):
        args = shots.parse_args(['--max-load', '0.8', '--wait', '30'])
        seen = []

        def run(command, env):
            seen.append((command, env))
            return subprocess.CompletedProcess(command, 3)

        with mock.patch.object(shots.perf_lock, 'measuring', self.measuring(False)):
            self.assertEqual(shots.locked_run(['--display', '640x480'], args, run=run), 3)
        command, env = seen[0]
        self.assertEqual(command[1:], [os.path.abspath(shots.__file__), '--display', '640x480',
                                       '--no-build'])
        self.assertEqual(env[shots.LOAD_ENV],
                         'under the measurement lock, the 1-minute load 0.50 at the start')

    def test_the_lock_is_asked_with_the_load_and_wait_given(self):
        asked = []

        @contextlib.contextmanager
        def held(what, max_load, wait):
            asked.append((max_load, wait))
            yield {'load_start': 0.1}

        args = shots.parse_args(['--max-load', '0.8', '--wait', '30'])
        with mock.patch.object(shots.perf_lock, 'measuring', held):
            shots.locked_run([], args, run=lambda c, env: subprocess.CompletedProcess(c, 0))
        self.assertEqual(asked, [(0.8, 30.0)])

    def test_a_machine_that_is_not_quiet_is_refused_and_nothing_runs(self):
        run = mock.Mock()
        with mock.patch.object(shots.perf_lock, 'measuring', self.measuring(True)), \
                mock.patch('sys.stderr', io.StringIO()) as err:
            self.assertEqual(shots.locked_run([], shots.parse_args([]), run=run), 75)
        run.assert_not_called()
        self.assertIn('refused, the machine is not quiet', err.getvalue())

    def test_the_default_wait_is_short(self):
        self.assertEqual(shots.parse_args([]).wait, 60)


class ConsoleSnapshotTest(unittest.TestCase):
    def test_reading_preserves_the_childs_file_position(self):
        with tempfile.TemporaryFile(mode='w+') as out:
            out.write('certificate: ready\r\nclock: synchronized\n')
            out.flush()
            out.seek(5)
            position = out.tell()
            self.assertEqual(shots.lab.output(out),
                             'certificate: ready\nclock: synchronized\n')
            self.assertEqual(out.tell(), position)


if __name__ == '__main__':
    unittest.main()
