"""tools/screenshots/screenshots.py's dashboard run, shoot_dashboard, in Playwright's headless
Chromium shell against examples/hello-web/dashboard.html and its scripts served by a
local stand-in for the image (its JSON routes and /log's event stream from fixtures): the
panels counted filled only when the page's script has filled them, the traffic seen on the
server panel and the log, and every error on the page failing the run. Needs the shell
(`npx playwright install chromium`); no QEMU. Mutations: tools/tests/screenshots_mutations.json.
"""
import http.server
import importlib.util
import io
import json
import os
from pathlib import Path
import queue
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
_PATH = ROOT / 'tools' / 'screenshots' / 'screenshots.py'
_SPEC = importlib.util.spec_from_file_location('vtr_screenshots_dash', _PATH)
shots = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(shots)
APP = ROOT / 'examples' / 'hello-web'
SHELL = shots.headless_shell()

NTP = {'name': 'pool.ntp.org', 'wanted': 4,
       'time': {'time': '2026-12-18T10:20:30.123Z', 'quality': 'synchronized', 'stratum': 2,
                'offset_s': 0.000123, 'since_sync_s': 12.5},
       'system': {'synchronized': True, 'stratum': 2, 'leap': 0, 'poll_log2_s': 6,
                  'offset_s': 1.2e-05, 'jitter_s': 3e-05, 'frequency_ppm': -4.2},
       'sources': [{'server': '192.168.100.1:123', 'state': 'selected', 'reach': 255,
                    'stratum': 1, 'offset_s': 1.1e-05, 'delay_s': 0.0004,
                    'jitter_s': 2e-05}]}
STABILITY = {'tau0_s': 64, 'samples': 4, 'series': 1, 'points': [
    {'tau_s': 64, 'adev': 2e-07, 'mdev': 1.5e-07, 'tdev_s': 6e-06},
    {'tau_s': 128, 'adev': 1e-07, 'mdev': 8e-08, 'tdev_s': 5e-06}]}
# The page as it is before the image has anything: no time, no source, no sample, no
# counter object; the log stream says nothing.
EMPTY = {'/ntp': {'time': {}, 'system': {}, 'sources': []},
         '/stability': {'samples': 0, 'series': 0, 'points': []},
         '/metrics': {'uptime_s': 3.5}}


class Image:
    """The stand-in: ROUTES {path: JSON} (the metrics' `requests` counted per request
    driven), FILES {path: bytes} over the app's own files, and /log streaming LINES, each
    'LEVEL TEXT' as an event named for the level, as web::log_stream sends them (an error
    line's event is "err")."""

    def __init__(self, routes=None, files=None,
                 lines=('info boot', 'err GET /fail threw: 500', 'info ntp')):
        self.routes = dict({'/ntp': NTP, '/stability': STABILITY}, **(routes or {}))
        self.files = {'/': (APP / 'dashboard.html').read_bytes(),
                      '/dashboard.js': (APP / 'dashboard.js').read_bytes(),
                      '/metrics.js': (APP / 'metrics.js').read_bytes(),
                      '/log.js': (APP / 'log.js').read_bytes()}
        self.files.update(files or {})
        self.requests, self.log, self.stop = 0, queue.Queue(), threading.Event()
        self.log_ends = False  # /log ends once its lines are sent
        for line in lines:
            self.log.put(line)
        image = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def log_message(self, *args):
                pass

            def send(self, status, kind, body):
                self.send_response(status)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                if self.path == '/log':
                    return image.stream(self)
                if self.path in image.files:
                    kind = 'text/html' if self.path == '/' else 'text/javascript'
                    return self.send(200, kind, image.files[self.path])
                if self.path == '/metrics' and '/metrics' not in image.routes:
                    body = {'uptime_s': 93784.2,
                            'http': {'active_now': 1, 'requests': image.requests},
                            'requests': {'http1': {'2xx': image.requests, '4xx': 0}},
                            'memory': {'default_pool': {'chunks': 3},
                                       'pools': [{'name': 'conn', 'buffer_bytes': 16384,
                                                  'buffers': 4, 'leased': 1,
                                                  'bytes': 65536, 'failures': 0}],
                                       'pools_unlisted': 0}}
                elif self.path in image.routes:
                    body = image.routes[self.path]
                else:
                    return self.send(404, 'text/plain', b'not found\n')
                if isinstance(body, int):
                    return self.send(body, 'text/plain', b'refused\n')
                self.send(200, 'application/json', json.dumps(body).encode())

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.server.daemon_threads = True
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.url = 'http://127.0.0.1:%d/' % self.server.server_port

    def stream(self, handler):
        handler.send_response(200)
        handler.send_header('Content-Type', 'text/event-stream')
        handler.end_headers()
        while not self.stop.is_set():
            try:
                line = self.log.get(timeout=0.2)
            except queue.Empty:
                if self.log_ends:  # the stream ends: the browser waits ~3 s to reconnect
                    handler.close_connection = True
                    return
                continue
            level, text = line.split(' ', 1)
            handler.wfile.write(b'event: %s\ndata: %s\n\n' % (level.encode(), text.encode()))
            handler.wfile.flush()

    def request(self, method, path, body):
        """The traffic's HTTP/1.1 client: each request counted and logged."""
        self.requests += 1
        self.log.put('info %s %s' % (method, path))
        return {'POST': 201}.get(method, 200), ''

    def close(self):
        self.stop.set()
        self.server.shutdown()
        self.server.server_close()


@unittest.skipUnless(SHELL, 'no headless Chromium shell: npx playwright install chromium')
class DashboardTest(unittest.TestCase):
    def test_ensemble_profiles_use_real_values_and_escape_source_names(self):
        source = dict(NTP['sources'][0], server='<clock>', sent=17, accepted=15,
                      kisses=2, poll_log2_s=6, dispersion_s=0.0007,
                      root_delay_s=0.002, root_dispersion_s=0.003, since_added_s=128)
        image = Image(routes={'/ntp': dict(NTP, sources=[source])})
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({profile: document.getElementById('s').textContent"
                                ".includes('15 accepted / 17 sent')})", 10)
                text = page.evaluate("document.getElementById('ntp').textContent")
                self.assertIn('1 contributing / 1 discovered', text)
                self.assertIn('<clock>', text)
                self.assertIn('2 KoD', text)
                self.assertIn('poll 64 s', text)
                self.assertIn('age 128 s', text)
                self.assertEqual(page.evaluate("document.querySelectorAll('clock').length"), 0)

    def shoot(self, image, timeout):
        self.addCleanup(image.close)
        profile = tempfile.TemporaryDirectory()
        self.addCleanup(profile.cleanup)
        said = io.StringIO()
        with shots.cdp.Browser(SHELL, 800, 600, profile.name) as page:
            data = shots.shoot_dashboard(page, image.url, 800, timeout, image.request,
                                         log=lambda line: said.write(line + '\n'))
            server = page.evaluate("[...document.getElementById('m').rows]"
                                   ".map(r => [...r.cells].map(c => c.textContent))")
        return data, server, said.getvalue()

    def test_a_filled_dashboard_is_shot_after_its_traffic_shows(self):
        image = Image()
        data, server, said = self.shoot(image, 20)
        self.assertEqual(image.requests, len(shots.DASHBOARD_TRAFFIC))
        # One cell of the counters, joined to wrap within the page.
        self.assertEqual(server[0], ['http', 'active now 1 · requests %d' % image.requests])
        # The memory object a row of its own, each pool a row after it.
        self.assertEqual(server[2:], [['memory', 'default pool chunks 3 · pools unlisted 0'],
                                      ['pool conn', 'leased 1 of 4 · 16384 B each · 64 KiB']])
        self.assertIn('panels filled', said)
        self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')
        path = os.path.join(tempfile.mkdtemp(), 'shot.png')
        with open(path, 'wb') as f:
            f.write(data)
        width, height, _ = shots.png.read_png(path)
        self.assertEqual(width, 800)
        self.assertGreater(height, 600)  # as tall as the page, not the window

    def test_each_panel_left_empty_is_named(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: '
                                    r'clock, log, ntp, server, stability'):
            self.shoot(Image(routes=EMPTY, lines=()), 2)

    def test_the_log_needs_its_lines(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: log; its panels: '
                                    r'.*log "04 Live event log one one"$'):
            self.shoot(Image(lines=['info one'] * (shots.LOG_LINES - 1)), 2)

    def test_a_log_stream_that_ends_is_stale_whatever_it_showed(self):
        image = Image()
        image.log_ends = True
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: log; its panels: '
                                    r'.*log \(stale\) "04 Live event log boot GET /fail '
                                    r'threw: 500 ntp"(;|$)'):
            self.shoot(image, 2)

    def test_a_route_that_fails_marks_its_panel_and_is_reported(self):
        with self.assertRaisesRegex(RuntimeError, r'(?s)not filled after 2 s: stability; '
                                    r'its panels: .*stab \(stale\) "02 Stability.*; the dashboard '
                                    r'had \d+ errors:.*HTTP 503: http://\S+/stability'):
            self.shoot(Image(routes={'/stability': 503}), 2)

    def test_a_script_error_fails_a_filled_run(self):
        broken = (APP / 'metrics.js').read_bytes() + b'\nnope();\n'
        with self.assertRaisesRegex(RuntimeError, r'(?s)^the dashboard had \d+ errors:.*'
                                    r'exception: ReferenceError: nope is not defined'):
            self.shoot(Image(files={'/metrics.js': broken}), 20)


if __name__ == '__main__':
    unittest.main()
