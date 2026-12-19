"""Owned HTTP peers exercise the events harness's post-limit transition."""
import contextlib
import http.server
import importlib.util
from pathlib import Path
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch


PATH = Path(__file__).resolve().parents[2] / 'examples/hello-web/tests/events_linux_test.py'
SPEC = importlib.util.spec_from_file_location('events_linux_admission', PATH)
events = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(events)


@contextlib.contextmanager
def peer(busy=2, status=200, body=b'Hello from vtr!\n', fetch=200, upstream=None,
         close=False, fetch_body=None, fetch_delay=0):
    """Hold reclamation pending for `busy` accepts, then release exactly one slot.

    An admitted connection owns that slot until teardown. A fresh connection remains
    refused, including after a successful greeting; this exposes reconnect races.
    """
    calls = []
    owner = []

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def do_GET(self):  # noqa: N802
            calls.append((self.path, self.client_address))
            admitted = owner and owner[0] == self.client_address
            if not owner and len(calls) > busy:
                owner.append(self.client_address)
                admitted = True
            code = (fetch if self.path == '/fetch' else status) if admitted else 503
            if self.path == '/fetch' and upstream is not None:
                upstream.peers.append('::1')
            data = (self.date_time_string().encode() if self.path == '/fetch'
                    else body) if code == 200 or self.path == '/fetch' else b''
            if self.path == '/fetch' and fetch_body is not None:
                data = fetch_body
            if self.path == '/fetch':
                threading.Event().wait(fetch_delay)
            self.send_response(code)
            self.send_header('Content-Length', str(len(data)))
            if code == 503 or close:
                self.send_header('Connection', 'close')
            self.end_headers()
            self.wfile.write(data)

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    thread = threading.Thread(target=server.serve_forever, kwargs={'poll_interval': 0.01})
    thread.start()
    try:
        yield server.server_port, calls
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


class AdmissionTests(unittest.TestCase):
    def test_old_first_fetch_is_refused_while_cleanup_is_pending(self):
        with peer() as (port, calls):
            self.assertEqual(events.get(port, '/fetch')[0], 503)
            self.assertEqual([path for path, _ in calls], ['/fetch'])

    def test_delayed_recovery_retains_the_admitted_slot(self):
        with peer() as (port, calls):
            conn = events.admitted_connection(port)
            try:
                self.assertEqual(conn.auto_open, 0)
                conn.request('GET', '/fetch')
                response = conn.getresponse()
                self.assertEqual(response.status, 200)
                response.read()
            finally:
                conn.close()
            self.assertEqual([path for path, _ in calls], ['/', '/', '/', '/fetch'])
            self.assertEqual(calls[-1][1], calls[-2][1])

    def test_permanent_refusal_reaches_deadline(self):
        clock = [0.0]

        def advance(delay):
            clock[0] += delay

        with peer(busy=100000) as (port, calls):
            fake_time = SimpleNamespace(monotonic=lambda: clock[0], sleep=advance)
            with patch.object(events, 'time', fake_time), self.assertRaisesRegex(
                    RuntimeError, 'deadline'):
                events.admitted_connection(port, timeout=0.05)
            self.assertEqual(len(calls), 5)

    def test_successful_greeting_that_closes_is_not_admission(self):
        with peer(busy=0, close=True) as (port, calls):
            with self.assertRaisesRegex(RuntimeError, 'admission probe'):
                events.admitted_connection(port)
            self.assertEqual(len(calls), 1)

    def test_unexpected_response_is_fatal(self):
        for code, body in ((500, b''), (200, b'wrong')):
            with self.subTest(code=code), peer(0, code, body) as (port, calls):
                with self.assertRaisesRegex(RuntimeError, 'admission probe'):
                    events.admitted_connection(port)
                self.assertEqual(len(calls), 1)

    def test_real_fetch_caller_does_not_retry_failed_fetch(self):
        for code in (503, 200):
            upstream = type('Upstream', (), {'peers': []})()
            with self.subTest(code=code), peer(
                    fetch=code, upstream=upstream if code == 503 else None) as (port, calls):
                original = events.admitted_connection
                # A 200 Date-shaped body still needs an actual upstream request.
                with patch.object(events, 'admitted_connection', lambda: original(port)):
                    with self.assertRaises(RuntimeError):
                        events.check_fetch(upstream, '::1')
                self.assertEqual([path for path, _ in calls].count('/fetch'), 1)
                self.assertEqual(calls[-1][1], calls[-2][1])

    def test_real_fetch_caller_accepts_one_upstream_request(self):
        upstream = type('Upstream', (), {'peers': []})()
        with peer(upstream=upstream) as (port, calls):
            original = events.admitted_connection
            with patch.object(events, 'admitted_connection', lambda: original(port)):
                events.check_fetch(upstream, '::1')
            self.assertEqual([path for path, _ in calls].count('/fetch'), 1)

    def test_fetch_date_is_independent_of_admission(self):
        upstream = type('Upstream', (), {'peers': []})()
        with peer(upstream=upstream, fetch_body=b'wrong date') as (port, calls):
            original = events.admitted_connection
            with patch.object(events, 'admitted_connection', lambda: original(port)):
                with self.assertRaisesRegex(RuntimeError, "wanted 200"):
                    events.check_fetch(upstream, '::1')
            self.assertEqual([path for path, _ in calls].count('/fetch'), 1)

    def test_near_deadline_admission_preserves_fetch_io_budget(self):
        upstream = type('Upstream', (), {'peers': []})()
        # Admission begins at zero but its successful attempt starts with only
        # half a second left. The fetch peer deliberately responds later than that.
        clock = iter((0, 2.5))
        fake_time = SimpleNamespace(monotonic=lambda: next(clock))
        with peer(busy=0, upstream=upstream, fetch_delay=0.8) as (port, calls):
            original = events.admitted_connection

            def admit():
                with patch.object(events, 'time', fake_time):
                    conn = original(port)
                self.assertEqual(conn.sock.gettimeout(), 0.5)
                return conn

            with patch.object(events, 'admitted_connection', admit):
                events.check_fetch(upstream, '::1')
            self.assertEqual([path for path, _ in calls], ['/', '/fetch'])
            self.assertEqual(calls[0][1], calls[1][1])


if __name__ == '__main__':
    unittest.main()
