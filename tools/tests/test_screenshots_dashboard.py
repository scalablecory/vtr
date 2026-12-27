"""tools/screenshots/screenshots.py's dashboard run, shoot_dashboard, in Playwright's headless
Chromium shell against examples/hello-web/dashboard.html and its scripts served by a
local stand-in for the image (its JSON routes and /log's event stream from fixtures): the
panels counted filled only when the page's script has filled them, the traffic seen on the
server panel and the log, and every error on the page failing the run. Needs the shell
(`npx playwright install chromium`); no QEMU. Mutations: tools/tests/screenshots_mutations.json.
"""
import functools
import http.server
import importlib.util
import io
import json
import os
from pathlib import Path
import queue
import tempfile
import threading
import time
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
# The operations panel's colours, the theme's property names (colors.cpp's css_sheet): each
# lane's own, so a test can tell which lane a pixel is drawn in.
LANE_INK = ['#ff0000', '#ffff00', '#00ff00', '#00ffff', '#0000ff', '#ff00ff', '#ff8000',
            '#8000ff']
# The log's own (log.js): the time, the levels' and the operations' marks.
LOG_INK = {'text-faint': '#555555', 'info-text': '#0000aa', 'warning-text': '#aaaa00',
           'danger-text': '#aa0000', 'success-text': '#00aa00'}
THEME = (':root{color-scheme:light dark;--track:#202020;--text:#ffffff;--text-soft:#888888;'
         + ''.join('--lane-%d:%s;' % (n, ink) for n, ink in enumerate(LANE_INK))
         + ''.join('--%s:%s;' % role for role in LOG_INK.items())
         + '}\n').encode()
# /log's lines as the console writes them (vtr/log/console.hpp): an HTTP request still
# live, a DNS lookup it started that ended in 14 ms, an NTP query that failed, an event.
OPERATIONS = ('info +3.000 I http > #41 GET /now from 192.168.100.31',
              'info +3.001 I dns  > #42 lookup upstream.test (in #41)',
              'info +3.015 I dns  < #42 (14 ms) 192.168.100.1',
              'info +3.020 I ntp  > #43 query 192.168.100.3',
              'warning +3.040 W ntp  x #43 (20 ms) no reply',
              'info +3.050 I mdns vtr.local announced')
# The pixel at the middle of LANE's first sub-row (of another, SUB 5 pixels a row below):
# at X, or at the start of a bar plus 3 (px is waterfall.js's own scale, read in the same
# turn that draws). OPS_PIXEL % (LANE, X) or OPS_SUB % (LANE, SUB, X).
OPS_SUB = '''(() => {
wfBars(); const cv = document.getElementById('wc'), now = wfNow(), from = now - 4,
 x0 = 60, x1 = cv.width - 70, px = t => x0 + (t - from) / 4 * (x1 - x0),
 y = 6 + %d * 22 + 2 + %d * 5;
const x = %s;
return [...cv.getContext('2d').getImageData(Math.floor(x), y, 1, 1).data];
})()'''
OPS_PIXEL = '''(() => {
wfBars(); const cv = document.getElementById('wc'), now = wfNow(), from = now - 4,
 x0 = 60, x1 = cv.width - 70, px = t => x0 + (t - from) / 4 * (x1 - x0), y = 6 + %d * 22 + 2;
const x = %s;
return [...cv.getContext('2d').getImageData(Math.floor(x), y, 1, 1).data];
})()'''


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
                      '/log.js': (APP / 'log.js').read_bytes(),
                      '/waterfall.js': (APP / 'waterfall.js').read_bytes(),
                      '/zones.js': (APP / 'zones.js').read_bytes(),
                      # The image's is the theme's (colors.cpp, made when it compiles); the
                      # page's panels fill without it, the operations' colours from THEME.
                      '/theme.css': THEME}
        self.files.update(files or {})
        self.requests, self.log, self.stop = 0, queue.Queue(), threading.Event()
        self.targets = []  # each request's target, its query included, in arrival order
        # /log ends a second after its lines are sent. Until then the page is as if the log
        # had filled, so /stability is answered only once the browser asks for /log again:
        # it has marked the panel stale by then.
        self.log_ends = False
        self.log_ended = False
        self.reconnected = threading.Event()
        self.stream_delay = 0  # seconds before /log's head: a stream slow to open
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
                # Routed without the query, as web::router routes; the targets kept.
                path = self.path.split('?')[0]
                image.targets.append(self.path)
                if path == '/log':
                    return image.stream(self)
                if path in image.files:
                    kind = 'text/html' if path == '/' else \
                        'text/css' if path.endswith('.css') else 'text/javascript'
                    return self.send(200, kind, image.files[path])
                if path == '/metrics' and '/metrics' not in image.routes:
                    body = {'uptime_s': 93784.2,
                            'http': {'active_now': 1, 'requests': image.requests},
                            'requests': {'http1': {'2xx': image.requests, '4xx': 0}},
                            'memory': {'default_pool': {'chunks': 3},
                                       'pools': [{'name': 'conn', 'buffer_bytes': 16384,
                                                  'buffers': 4, 'leased': 1,
                                                  'bytes': 65536, 'failures': 0}],
                                       'pools_unlisted': 0}}
                elif path in image.routes:
                    if image.log_ends and path == '/stability':
                        image.reconnected.wait(60)
                    body = image.routes[path]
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
        if self.log_ended:  # the browser's reconnection: held, so the panel stays stale
            self.reconnected.set()
            self.stop.wait()
            handler.close_connection = True
            return
        self.stop.wait(self.stream_delay)
        handler.send_response(200)
        handler.send_header('Content-Type', 'text/event-stream')
        handler.end_headers()
        if self.log_ends:  # the browser waits this many ms, not ~3 s, to ask again
            handler.wfile.write(b'retry: 50\n\n')
        while not self.stop.is_set():
            try:
                line = self.log.get(timeout=1 if self.log_ends else 0.2)
            except queue.Empty:
                if self.log_ends:
                    self.log_ended = True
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


# Whether the page has come to rest: each route's answer drawn, or its panel marked stale,
# and the log showing %d lines with the class "%s".
AT_REST = '''(() => {
const $ = i => document.getElementById(i), stale = i => $(i).className == 'stale';
return ($('v').rows.length > 0 || stale('clock')) && ($('t').textContent != '' || stale('stab')) &&
 ($('u').textContent != '' || stale('srv')) &&
 $('l').children.length == %d && $('log').className == '%s';
})()'''


def clock_at_rest(page, at_rest, timeout, most=30, now=time.monotonic):
    """A clock for wait_until on a page that never fills: it stands at 0 until AT_REST holds
    in PAGE and wait_until has looked once more, and then each reading is TIMEOUT later.
    What was missing then is what the page leaves out, however slow the machine: by the
    wall, a loaded one reached the timeout with panels missing that were still to come. A
    RuntimeError when the page is not at rest in MOST real seconds."""
    start, readings = now(), []  # those since the page came to rest

    def clock():
        if not readings and not page.evaluate(at_rest):
            if now() - start > most:
                raise RuntimeError('the page did not come to rest in %d s' % most)
            return 0
        readings.append(None)
        return timeout * (len(readings) - 1)
    return clock


class SlowPage:
    """A page whose panels fill one a look: EVALUATED is what wait_until sees then."""

    def __init__(self):
        self.looks = 0

    def evaluate(self, expression):
        if expression == 'at rest':
            return self.looks >= 3
        self.looks += 1
        return {'clock': self.looks > 1, 'ntp': self.looks > 2, 'log': False}

    def wait(self, clock):
        shots.cdp.Browser.wait_until(self, 'panels', 2, clock=clock, sleep=lambda s: None)


class ClockAtRest(unittest.TestCase):
    def test_a_slow_page_is_judged_once_it_is_at_rest(self):
        """The wall clock of a loaded machine, 5 s a look, blames panels yet to fill."""
        wall = iter(range(0, 100, 5))
        with self.assertRaisesRegex(RuntimeError, 'not filled after 2 s: clock, log, ntp$'):
            SlowPage().wait(lambda: next(wall))
        page = SlowPage()
        with self.assertRaisesRegex(RuntimeError, 'not filled after 2 s: log$'):
            page.wait(clock_at_rest(page, 'at rest', 2, now=lambda: 0))
        self.assertEqual(page.looks, 4)  # one more after the page came to rest

    def test_a_page_that_never_rests_is_given_up(self):
        page, seconds = SlowPage(), iter(range(100))
        page.evaluate = lambda e: {'log': False} if e != 'at rest' else False
        with self.assertRaisesRegex(RuntimeError, 'did not come to rest in 30 s'):
            page.wait(clock_at_rest(page, 'at rest', 2, now=lambda: next(seconds)))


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

    def test_the_operations_panel_draws_the_logs_operations_by_lane_and_zone(self):
        image = Image(lines=OPERATIONS)
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({operations: document.getElementById('z2').textContent"
                                ".includes('no reply')})", 10)
                zones = [page.evaluate("document.getElementById('z%d').textContent" % z)
                         .split('\n') for z in range(3)]
                live = page.evaluate(OPS_PIXEL % (0, 'x1 - 20'))
                ended = page.evaluate(OPS_PIXEL % (3, 'px(3.001) + 3'))
                failed = page.evaluate(OPS_SUB % (3, 1, 'px(3.020) + 3'))
                quiet = page.evaluate(OPS_PIXEL % (2, 'x1 - 20'))
                names = page.evaluate('[WL.map(n => n.toUpperCase()), WC]')
        words = [[row.split() for row in zone] for zone in zones]
        # Each zone's header counts its live rows; a row is its state's mark, the lane, the
        # message, what the end said (the start's text left out), and the time taken.
        self.assertEqual(words[0][0], ['Web', '1', 'in', 'progress'])
        self.assertEqual(words[0][1][:6], ['◌', 'HTTP', 'GET', '/now', 'from',
                                           '192.168.100.31'])
        self.assertEqual(len(words[0]), 2)
        self.assertEqual(words[1], [['Network', 'idle'],
                                    ['✓', 'DNS', 'lookup', 'upstream.test', '192.168.100.1',
                                     '14', 'ms'],
                                    ['•', 'MDNS', 'vtr.local', 'announced']])
        self.assertEqual(words[2], [['Time', 'idle'],
                                    ['✗', 'NTP', 'query', '192.168.100.3', 'no', 'reply',
                                     '20', 'ms']])
        # Four lanes, the last holding the other five categories.
        self.assertEqual(names, [['HTTP', 'TLS', 'NET', 'OTHER'],
                                 ['http', 'tls', 'net', 'dns dhcp mdns ntp boot']])
        # The live request's bar runs to now in its category's ink, whole; in OTHER, the
        # ended lookup's is DNS's ink at 0.3 over the track, and the failed query's on the
        # next sub-row NTP's (#ff8000); NET's lane, with nothing, is the track.
        self.assertEqual(live, [255, 0, 0, 255])
        self.assertTrue(80 <= ended[1] <= 120 and ended[0] < 40 and ended[2] < 40, ended)
        self.assertTrue(80 <= failed[0] <= 120 and 50 <= failed[1] <= 70 and failed[2] < 40,
                        failed)
        self.assertEqual(quiet, [32, 32, 32, 255])

    def test_four_lanes_leave_their_height_to_the_zones_lines(self):
        # The canvas is four lanes tall, 6 + 4 * 22 (eight would be 182); each zone keeps 13
        # ended lines (9 and one for each of the four lanes the merge saves), against 9.
        lines = tuple('info +3.%03d I dns  > #%d lookup n%d.test' % (n, 50 + n, n)
                      for n in range(16)) + \
            tuple('info +3.%03d I dns  < #%d (1 ms) %s' % (100 + n, 50 + n,
                                                           'last' if n == 15 else 'done')
                  for n in range(16))
        height, rows = self.operations(
            lines, 'last',
            "[document.getElementById('wc').height,"
            " document.getElementById('z1').textContent.split('\\n').length]")
        self.assertEqual(height, 94)
        self.assertEqual(rows, 1 + 13)  # the header and the zone's lines

    def operations(self, lines, until, expression):
        """EXPRESSION evaluated on the dashboard once /log has sent LINES and the zones' text
        holds UNTIL."""
        image = Image(lines=lines)
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({operations: [0, 1, 2].map(z => document.getElementById("
                                "'z' + z).textContent).join().includes('%s')})" % until, 10)
                return page.evaluate(expression)

    def test_a_row_pointed_at_or_clicked_marks_its_chain_by_the_parents_the_lines_name(self):
        # A connection (#40) with a handshake (#44) and two requests (#41, #43) on it; #41
        # started a lookup (#42), which started a connect (#45), which carries a fetch (#46,
        # in the Web zone, so above its parent's zone: found on a second pass). Pointing at
        # #41 marks it, its connection and the three below it, each with its own lane's
        # colour, and not the handshake or the other request; leaving the zone clears them;
        # a click keeps the mark after the pointer leaves, and a second click lets it go.
        lines = ('info +3.000 I net  > #40 client 10.0.0.4',
                 'info +3.001 I tls  > #44 handshake (in #40)',
                 'info +3.002 I http > #41 GET /a (in #40)',
                 'info +3.003 I dns  > #42 lookup up.test (in #41)',
                 'info +3.004 I net  > #45 connect up.test (in #42)',
                 'info +3.005 I http > #46 GET up.test/ (in #45)',
                 'info +3.010 I http > #43 GET /b (in #40)')
        marked = ("[...document.querySelectorAll('.zones span')].filter(s => s.style.boxShadow)"
                  ".map(s => [+s.dataset.id, getComputedStyle(s).boxShadow.split(')')[0]"
                  " + ')'])")
        row = "document.querySelector('.zones span[data-id=\"41\"]')"
        zone = "document.getElementById('z0')"
        image = Image(lines=lines)
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({operations: document.getElementById('z0').textContent"
                                ".includes('GET /b')})", 10)
                self.assertEqual(page.evaluate(marked), [])
                page.evaluate(row + ".dispatchEvent(new MouseEvent('mouseover', "
                              "{bubbles: true}))")
                page.wait_until("({marked: %s.length > 0})" % marked, 5, pause=0.1)
                hovered = sorted(page.evaluate(marked))
                page.evaluate(zone + ".dispatchEvent(new MouseEvent('mouseleave'))")
                page.wait_until("({cleared: %s.length == 0})" % marked, 5, pause=0.1)
                page.evaluate(row + ".click()")
                page.evaluate(zone + ".dispatchEvent(new MouseEvent('mouseleave'))")
                page.wait_until("({marked: %s.length > 0})" % marked, 5, pause=0.1)
                kept = sorted(page.evaluate(marked))
                page.evaluate(row + ".click()")
                page.wait_until("({cleared: %s.length == 0})" % marked, 5, pause=0.1)
        http, dns, net = 'rgb(255, 0, 0)', 'rgb(0, 255, 0)', 'rgb(255, 0, 255)'
        self.assertEqual(hovered, [[40, net], [41, http], [42, dns], [45, net], [46, http]])
        self.assertEqual(kept, hovered)

    def test_the_log_colours_each_part_of_a_line_from_the_themes_properties(self):
        # Lines as /log sends them, the console's SGR codes in them (vtr/log/console.hpp):
        # an info start, a warning's failure, an error, a cancelled end and a done one, and a
        # line of no category the page knows. Each span's colour is the property's, never the
        # SGR palette's.
        sgr = lambda code, text: '\x1b[%dm%s\x1b[0m' % (code, text)
        lines = ('info ' + '+3.000 ' + sgr(37, 'I') + ' ' + sgr(36, 'dns') + '  ' +
                 sgr(97, '>') + ' #4 lookup a.test',
                 'warning +3.010 ' + sgr(93, 'W') + ' ' + sgr(94, 'ntp') + '  ' + sgr(91, 'x') +
                 ' #5 (20 ms) ' + sgr(93, 'no reply'),
                 'err +3.020 ' + sgr(91, 'E') + ' ' + sgr(37, 'http') + ' ' +
                 sgr(91, 'GET /fail threw: 500'),
                 'info +3.030 ' + sgr(37, 'I') + ' ' + sgr(96, 'mdns') + ' ' + sgr(93, '<') +
                 ' #6 (2 s) cancelled',
                 'info +3.040 ' + sgr(37, 'I') + ' ' + sgr(36, 'dns') + '  ' + sgr(92, '<') +
                 ' #4 (40 ms) a.test → 10.0.0.9',
                 'info +3.050 ' + sgr(37, 'I') + ' ' + sgr(95, 'shop') + ' order 7')
        image = Image(lines=lines)
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({log: document.getElementById('l').textContent"
                                ".includes('order 7')})", 10)
                spans = page.evaluate(
                    "[...document.querySelectorAll('#l div')].slice(-6).map(d => [...d.children]"
                    ".filter(s => s.textContent.trim()).map(s => [s.textContent.trim(), "
                    "getComputedStyle(s).color]))")
        rgb = lambda ink: 'rgb(%d, %d, %d)' % tuple(int(ink[n:n + 2], 16) for n in (1, 3, 5))
        faint, text = rgb(LOG_INK['text-faint']), 'rgb(255, 255, 255)'
        warn, danger = rgb(LOG_INK['warning-text']), rgb(LOG_INK['danger-text'])
        dns, ntp, http, mdns = (rgb(LANE_INK[n]) for n in (2, 6, 0, 4))
        self.assertEqual(spans[0][:4], [['+3.000', faint], ['I', text], ['dns', dns],
                                        ['>', text]])
        self.assertEqual(spans[1][:4], [['+3.010', faint], ['W', warn], ['ntp', ntp],
                                        ['x', danger]])
        self.assertEqual(spans[1][-1], ['no reply', warn])  # a warning's message
        self.assertEqual(spans[2][1:], [['E', danger], ['http', http],
                                        ['GET /fail threw: 500', danger]])
        self.assertEqual(spans[3][2:4], [['mdns', mdns], ['<', warn]])  # cancelled
        self.assertEqual(spans[4][3], ['<', rgb(LOG_INK['success-text'])])  # done
        # An info's message has no colour of its own: the page's text (the stand-in's theme
        # gives the body none, so black).
        self.assertEqual(spans[4][-1][1], 'rgb(0, 0, 0)')
        self.assertEqual(spans[5][2], ['shop', 'rgb(136, 136, 136)'])  # no lane: text-soft

    def test_the_displays_asides_are_drawn_and_the_log_leaves_them_out_as_the_console(self):
        # A host's boot step as /log sends it (an aside event of cat::boot), beside a DNS one
        # whose lane is another zone's, and a request's acknowledgment (an aside progress
        # after its end): the zones and the waterfall draw them, the text log has no line
        # for either; another progress, and the request's own lines, are lines.
        lines = ('info +1.192 I boot platform ready, 208 MiB of memory in 9 regions',
                 'info +1.300 I dns  > #4 lookup a.test',
                 'info +3.000 I http > #41 GET / HTTP/1.1',
                 'info +3.002 I http < #41 (2 ms) 10.0.0.4 GET / HTTP/1.1 200',
                 'info +3.090 I http ~ #41 acked at 90.000 ms',
                 'info +3.095 I dns  ~ #4 acked at upstream',
                 'info +3.100 I mdns vtr.local announced')
        image = Image(lines=lines)
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                # The zones are drawn on the waterfall's timer, after the log's line.
                page.wait_until("({log: document.getElementById('l').textContent"
                                ".includes('announced'), zones: document.getElementById('z0')"
                                ".textContent.includes('BOOT')})", 10)
                web = page.evaluate("document.getElementById('z0').textContent")
                log = page.evaluate("[...document.querySelectorAll('#l div')]"
                                    ".map(d => d.textContent)")
                ticks = page.evaluate("bars[0].filter(b => b.tick).map(b => b.s)")
                other = page.evaluate("bars[3].filter(b => b.tick).map(b => [b.s, b.i])")
        self.assertIn('• BOOT platform ready, 208 MiB', web)  # the row cut at 800 px
        self.assertEqual(ticks, [3.09])
        # The boot step and the announcement, ticks in OTHER, each in its own colour.
        self.assertEqual(other, [[1.192, 7], [3.1, 4]])
        self.assertTrue(log == ['+1.300 I dns  > #4 lookup a.test',
                                '+3.000 I http > #41 GET / HTTP/1.1',
                                '+3.002 I http < #41 (2 ms) 10.0.0.4 GET / HTTP/1.1 200',
                                '+3.095 I dns  ~ #4 acked at upstream',
                                '+3.100 I mdns vtr.local announced'], log)

    def test_the_page_tags_its_requests_and_its_zones_mark_its_own_rows_you(self):
        # Every request the page's script makes carries the page's tag, /log's and each fetch's;
        # of four lines from one address, the two with that tag say "you" at their label's
        # end and those with another page's tag, or one that starts with it, do not.
        image = Image(lines=())
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.cdp.Browser(SHELL, 800, 600, profile) as page:
                page.attach()
                page.navigate(image.url)
                page.wait_until("({tag: typeof you == 'string' && you.length == 7})", 10)
                tag = page.evaluate('you')
                for n, query in enumerate(('?you=' + tag, '?a=1&you=' + tag, '?you=zz00zz0',
                                           '?you=' + tag + 'x')):
                    image.log.put('info +3.%03d I http > #%d 10.0.0.4 GET /metrics%s HTTP/1.1'
                                  % (n, 50 + n, query))
                image.log.put('info +3.009 I mdns fetch /x?you=' + tag +
                              '&you=zz00zz0&b=2&you=k done')
                page.wait_until("({rows: document.getElementById('z0').textContent"
                                ".split('\\n').length == 5 && document.getElementById('l')"
                                ".textContent.includes('done')})", 10)
                rows = page.evaluate("document.getElementById('z0').textContent")
                log = page.evaluate("[...document.querySelectorAll('#l div')]"
                                    ".map(d => d.textContent)")
        # A live row ends in its label, the state's "…" and the time so far ("0.1 s").
        rows = [row.split() for row in rows.split('\n')[1:]]
        self.assertEqual([row[-4] == 'you' for row in rows], [True, True, False, False], rows)
        # No path shown holds a tag, this page's or another's: the rows and the log's lines
        # read as the paths were asked for.
        self.assertEqual([row[4] for row in rows], ['/metrics', '/metrics?a=1', '/metrics',
                                                    '/metrics'], rows)
        self.assertTrue(log[-5:] == ['+3.000 I http > #50 10.0.0.4 GET /metrics HTTP/1.1',
                                     '+3.001 I http > #51 10.0.0.4 GET /metrics?a=1 HTTP/1.1',
                                     '+3.002 I http > #52 10.0.0.4 GET /metrics HTTP/1.1',
                                     '+3.003 I http > #53 10.0.0.4 GET /metrics HTTP/1.1',
                                     '+3.009 I mdns fetch /x?b=2 done'], log)
        # The page's own files load before its script runs, untagged; what the script asks
        # for carries the tag.
        later = [target for target in image.targets if target not in image.files]
        self.assertTrue(later and all(target.endswith('you=' + tag) for target in later),
                        later)
        self.assertTrue(any(target.startswith('/log?') for target in later), later)
        self.assertTrue(any(target.startswith('/metrics?') for target in later), later)

    def test_the_held_dashboard_is_open_with_its_tagged_stream_while_the_block_runs(self):
        # The animation's page (held_dashboard): by the block's start its /log stream, with
        # the page's tag, is open, so the display already knows it as the visitor; a stream
        # slow to open is waited for.
        image = Image(lines=())
        image.stream_delay = 1.5
        self.addCleanup(image.close)
        with tempfile.TemporaryDirectory() as profile:
            with shots.held_dashboard(SHELL, 800, profile, image.url, 10) as page:
                tag = page.evaluate('you')
                state = page.evaluate('feed.readyState')
                streams = [t for t in image.targets if t.startswith('/log?')]
        self.assertEqual(state, 1)  # OPEN
        self.assertEqual(streams, ['/log?you=' + tag])

    def test_a_live_bar_takes_a_sub_row_no_bar_holds_at_its_start_ended_ones_included(self):
        # A lookup of 1 ms, drawn 6 px wide (about 50 ms), then one 9 ms after its end: on
        # the ended one's row they would overlap. A third, a second later, finds both rows
        # free again and takes the first.
        rows = self.operations(('info +3.000 I dns  > #1 lookup a.test',
                                'info +3.001 I dns  < #1 (1 ms) 192.168.100.1',
                                'info +3.010 I dns  > #2 lookup b.test',
                                'info +4.010 I dns  > #3 lookup c.test'),
                               'c.test', 'bars[3].map(b => b.row)')  # OTHER's
        self.assertEqual(rows, [0, 1, 0])

    def test_an_ended_requests_acknowledgment_is_a_tick_in_its_lane_at_its_time(self):
        # The acknowledgment comes after the end (event_log.hpp's request_acked); another
        # progress of an operation the panel does not hold draws nothing.
        ticks = self.operations(('info +3.000 I http > #41 GET / HTTP/1.1',
                                 'info +3.002 I http < #41 (2 ms) 10.0.0.4 GET / HTTP/1.1 200',
                                 'info +3.090 I http ~ #41 acked at 90.000 ms',
                                 'info +3.100 I http ~ #44 sending 200',
                                 'info +3.200 I mdns vtr.local announced'),
                                'announced', 'bars[0].filter(b => b.tick).map(b => b.s)')
        self.assertEqual(ticks, [3.09])

    def test_bars_keep_their_place_when_the_times_go_from_uptime_to_utc(self):
        # A lookup started at uptime 3 s ends at 10:20:30.50 UTC (NTP synchronized between):
        # its bar is as long as the time the page saw pass, not ten hours, and a lookup
        # started at UTC after it lies after its start; one live across the change counts
        # its time in its zone row from where it began, not from midnight.
        span, later, live = self.operations(
            ('info +3.000 I dns  > #1 lookup a.test',
             'info +3.100 I dns  > #3 lookup c.test',
             'info 10:20:30.50 I dns  < #1 (40 ms) 192.168.100.1',
             'info 10:20:30.60 I dns  > #2 lookup b.test'),
            'b.test', '[bars[3][0].e - bars[3][0].s, bars[3][2].s - bars[3][0].s, '
            'wfNow() - ops[3].s]')
        self.assertTrue(0 <= span < 5, span)
        self.assertTrue(0 < later < 5, later)
        self.assertTrue(0 < live < 5, live)

    def shoot(self, image, timeout, at_rest=None):
        """What shoot_dashboard makes of IMAGE. AT_REST, (log lines, log class): the page
        never fills, and its time runs out once it is at rest so."""
        self.addCleanup(image.close)
        profile = tempfile.TemporaryDirectory()
        self.addCleanup(profile.cleanup)
        said = io.StringIO()
        with shots.cdp.Browser(SHELL, 800, 600, profile.name) as page:
            if at_rest:
                page.wait_until = functools.partial(
                    page.wait_until, clock=clock_at_rest(page, AT_REST % at_rest, timeout))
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

    def test_a_full_log_panel_shows_the_traffic_by_its_last_line(self):
        # More lines than log.js keeps (200): the panel's count stays, its last line moves.
        image = Image(lines=['info boot %d' % n for n in range(230)])
        data, _, said = self.shoot(image, 20)
        self.assertIn('panels filled', said)
        self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')

    def test_each_panel_left_empty_is_named(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: '
                                    r'clock, log, ntp, server, stability'):
            self.shoot(Image(routes=EMPTY, lines=()), 2, (0, ''))

    def test_the_log_needs_its_lines(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: log; its panels: '
                                    r'.*log "05 Live event log one one"$'):
            self.shoot(Image(lines=['info one'] * (shots.LOG_LINES - 1)), 2,
                       (shots.LOG_LINES - 1, ''))

    def test_the_operations_panel_needs_its_script(self):
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: operations; '):
            self.shoot(Image(files={'/waterfall.js': b'\n'}), 2, (3, ''))

    def test_a_log_stream_that_ends_is_stale_whatever_it_showed(self):
        image = Image()
        image.log_ends = True
        with self.assertRaisesRegex(RuntimeError, r'not filled after 2 s: log; its panels: '
                                    r'.*log \(stale\) "05 Live event log boot GET /fail '
                                    r'threw: 500 ntp"(;|$)'):
            self.shoot(image, 2, (3, 'stale'))

    def test_a_route_that_fails_marks_its_panel_and_is_reported(self):
        with self.assertRaisesRegex(RuntimeError, r'(?s)not filled after 2 s: stability; '
                                    r'its panels: .*stab \(stale\) "02 Stability.*; the dashboard '
                                    r'had \d+ errors:.*HTTP 503: http://\S+/stability'):
            self.shoot(Image(routes={'/stability': 503}), 2, (3, ''))

    def test_a_script_error_fails_a_filled_run(self):
        broken = (APP / 'metrics.js').read_bytes() + b'\nnope();\n'
        with self.assertRaisesRegex(RuntimeError, r'(?s)^the dashboard had \d+ errors:.*'
                                    r'exception: ReferenceError: nope is not defined'):
            self.shoot(Image(files={'/metrics.js': broken}), 20)


if __name__ == '__main__':
    unittest.main()
