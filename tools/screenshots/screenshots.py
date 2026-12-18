#!/usr/bin/env python3
"""Takes hello-web's screenshots (showcases/hello-web.md, the root README's teaser) from the booted
image, not drawn: the event log on the QEMU display (an animated GIF from boot through the traffic,
and its last frame as a PNG), the error page for GET /fail and /fail/plain as a headless browser
shows it, and the dashboard at GET / live in headless Chromium. Writes them under
examples/hello-web/docs/ with docs/README.md captioning each with what it shows and the build it
came from.

usage: tools/screenshots/screenshots.py [--image IMG] [--no-build] [--out DIR]
                                        [--display WxH] [--interval S] [--page-width PX]
                                        [--dashboard-width PX] [--dashboard-wait S]

To retake them (after a change to what they show: the event log's lines or colors, the status line,
the error page, the dashboard, the routes): run it with no arguments (about five minutes, most of
it the dashboard's stability charts waiting on NTP), look at the pictures, and
commit them with docs/README.md. It builds hello_web on kvm-x86_64 (--image IMG and --no-build use
an image already built), then takes the measurement lock (tools/perf/lock.py: the 1-minute load
under --max-load, 1.0, and no build running, waiting up to --wait seconds, 60, else it refuses with
exit 75; the lead takes the set in a quiet window, `measure` skill): the request times on the log
are the machine's, so a run under load shows them slow and uneven. docs/README.md records the load
at the start and the end. --unlocked takes a draft without the lock, and docs/README.md says so:
such a set is for looking at, not for committing. Then in an unprivileged network namespace (the lab
of examples/hello-web/tests/hello_qemu_test.py: dnsmasq's lease and DNS, chronyd as pool.ntp.org)
boots it under QEMU with `VGA,xres=W,yres=H` (--display, 800x480 by default: the text grid's scale
1, 100 columns for the status line and 29 rows of log, so the log fills the picture). From the
grid's first picture it takes a QMP screendump every --interval seconds (0.25). It waits for NTP's
first adjustment, logged as the clock moving from the RTC's time to NTP's (by a step or a slew:
QEMU's RTC follows the host's clock, so it is usually a slew), then drives TRAFFIC: HTTP/1.1 on port
80 and HTTP/2 on port 443 alternating, the HTTP/2 requests on one connection (one handshake line,
then its requests), JSON GETs and POSTs, a 404, a 400 and the two failing routes. Then, the console
quiet, the last screendump; and each failing route's page (fetched as text/html during the traffic)
rendered by headless Chromium (Playwright's, in ~/.cache/ms-playwright) or else `firefox --headless`
at --page-width pixels, cropped to its content. Last, the dashboard: GET / loaded live in headless
Chromium (driven over its DevTools pipe, cdp.py) --dashboard-width pixels wide, waited on until the
page's script has filled each panel (PANELS: the clock, the NTP sources, both stability charts,
the server panel and LOG_LINES lines of the log over SSE; up to --dashboard-wait seconds, 240: the
charts need three NTP polls 64 s apart), then DASHBOARD_TRAFFIC driven and waited on until the
server panel and the log show it, and the page taken whole. Any script exception, console error,
failed request or status of 400 or more on the page fails the run, naming each.

The GIF is written by gif.py, exact (the screen's colors are its color table), each frame
the rectangle that changed, played faster than the run took (BOOT_SPEED until the traffic
starts, PLAYBACK_SPEED after), a wait with nothing changing played at most IDLE_CAP_CS of
the run's time,
the last frame held LAST_FRAME_CS, looping; over MAX_GIF_BYTES it refuses (take frames
less often). Every PNG is written indexed when it has at most 256 colors, then optimized
losslessly by the first of oxipng, zopflipng and optipng found (tools/README.md says how
to get oxipng); with none the run refuses before booting. Needs chronyd, dnsmasq, KVM and
QEMU (as hello_web_qemu does), and Playwright's headless Chromium shell for the dashboard. Its
tests: tools/tests/test_screenshots.py, test_screenshots_png.py, test_screenshots_gif.py,
test_screenshots_h2.py, test_screenshots_cdp.py and test_screenshots_dashboard.py (on fixtures;
no QEMU run).
"""
import argparse
import datetime
import glob
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import http.client
import json

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import cdp  # noqa: E402
import gif  # noqa: E402
import h2  # noqa: E402
import png  # noqa: E402
import importlib.util  # noqa: E402

# tools/perf/lock.py by path: its module name `lock` is too plain to put on sys.path.
_LOCK_SPEC = importlib.util.spec_from_file_location(
    'vtr_perf_lock', os.path.join(ROOT, 'tools', 'perf', 'lock.py'))
perf_lock = importlib.util.module_from_spec(_LOCK_SPEC)
_LOCK_SPEC.loader.exec_module(perf_lock)
# The run inside the lock: the parent holding it sets this to the load phrase it saw at the
# start, and the run it starts (the script again) skips the build and the lock.
LOAD_ENV = 'VTR_SHOTS_LOAD'

PRESET = 'kvm-x86_64'
IMAGE = os.path.join(ROOT, 'build', PRESET, 'vtr', 'hello-web', 'hello_web.img')
OUT = os.path.join(ROOT, 'examples', 'hello-web', 'docs')
HOST = 'vtr.local'
# Seconds between the traffic's steps: each line scrolls in on a frame of its own.
STEP_PAUSE_S = 0.4
ATTEMPTS = 2  # boots, again when the first adjustment's line is missing from the console
# The animation plays this many times faster than the run took (the owner, 2026-12-15):
# the boot (the lease, mDNS, NTP: long waits with little on screen) until the traffic
# starts at BOOT_SPEED, the traffic at PLAYBACK_SPEED.
BOOT_SPEED = 4
PLAYBACK_SPEED = 2
LAST_FRAME_CS = 300  # the pause on the last frame before the animation loops, uncapped
# The longest a wait with nothing changing plays, in the run's time: divided by the
# frame's speed, as its delay is.
IDLE_CAP_CS = 100
MAX_GIF_BYTES = 1_000_000

# The traffic, in order: ('h1', request) is one HTTP/1.1 request on a kept-alive
# connection to port 80; ('h2', [request, ...]) sends its requests at once as streams of
# the one HTTP/2 connection to port 443 (opened at the first such step) and waits for all
# of them. A request is (method, path, JSON body or None, the status wanted, the file its
# body is saved as or None).
TRAFFIC = [
    ('h1', ('GET', '/', None, 200, None)),
    ('h2', [('GET', '/items/1', None, 200, None), ('GET', '/items/2', None, 200, None)]),
    ('h1', ('POST', '/items', {'name': 'over HTTP/1.1'}, 201, None)),
    ('h2', [('GET', '/now', None, 200, None), ('GET', '/items/9', None, 404, None)]),
    ('h1', ('GET', '/items/3', None, 200, None)),
    ('h2', [('POST', '/items', {'name': 'over HTTP/2'}, 201, None)]),
    ('h1', ('GET', '/fail', None, 500, 'fail.html')),
    ('h2', [('GET', '/items/4', None, 200, None), ('GET', '/ntp', None, 200, None),
            ('GET', '/cert', None, 200, None)]),
    ('h1', ('POST', '/items', {'name': 7}, 400, None)),
    ('h2', [('GET', '/stability', None, 200, None), ('GET', '/now', None, 200, None)]),
    ('h1', ('GET', '/fail/plain', None, 500, 'fail-plain.html')),
    ('h2', [('GET', '/items/0', None, 200, None)]),
    ('h1', ('GET', '/now', None, 200, None)),
]

# The pictures: file, what it is made from ('animation': the boot's screendumps;
# 'display': the last one; else the page kept by TRAFFIC), caption.
SHOTS = [
    ('event-log.gif', 'animation',
     'The event log on the QEMU display from boot: the status line (address, uptime then '
     'UTC, requests, NTP stratum and offset), the lease, mDNS, DNS and NTP, the times '
     'stamped ~ from the RTC until the clock moves to NTP\'s, then HTTP/1.1 requests '
     'scrolling in interleaved '
     'with HTTP/2 ones on one TLS connection (one handshake, then its requests), JSON GETs '
     'and POSTs, a 404, a 400, and the two failing routes in red.'),
    ('event-log.png', 'display',
     'The animation\'s last frame, for places that do not animate.'),
    ('error-page-fail.png', 'fail.html',
     'GET /fail with web::error_page{}: the vtr::failure kind, its code and what(), and the '
     'stack trace of the raise.'),
    ('error-page-fail-plain.png', 'fail-plain.html',
     'GET /fail/plain: an exception of the application\'s own type, its what() with <, & '
     'and " escaped, and the trace of its throw.'),
    ('dashboard.png', 'dashboard',
     'GET / in headless Chromium after the traffic: the dashboard\'s clock and NTP sources '
     'from /ntp, the clock\'s stability (ADEV, MDEV and TDEV) from /stability, the server '
     'panel from /metrics.js and /metrics, and the live log streamed over SSE from /log, '
     'each panel filled by the page\'s own script.'),
]

# The dashboard's panels, each true once the page's script has filled it from its route
# (dashboard.html, metrics.js, log.js): a panel the script marked stale is not filled; the
# stability charts are filled once each has a point (a circle: the first estimate is one
# averaging time, whose line has no length).
PANELS = '''(() => {
const $ = i => document.getElementById(i), fresh = i => $(i).className == '';
return {
 clock: fresh('clock') && !/^(\\u2026|no time yet)/.test($('c').textContent.trim()),
 ntp: fresh('ntp') && $('s').querySelectorAll('td').length > 0,
 stability: fresh('stab') && $('t').textContent != '' &&
   !!$('a').querySelector('circle') && !!$('d').querySelector('circle'),
 server: fresh('srv') && $('u').textContent != '' && $('m').rows.length > 0,
 log: fresh('log') && $('l').children.length >= %d};
})()'''
LOG_LINES = 3  # the log panel's lines over SSE before it counts as filled
# What each panel shows, for a run whose panels did not fill: its id, (stale) when the
# script marked it so, and the start of its text.
PANEL_TEXT = ("[...document.querySelectorAll('section')].map(s => s.id + "
              "(s.className ? ' (' + s.className + ')' : '') + ' ' + "
              "JSON.stringify(s.innerText.replace(/\\s+/g, ' ').trim().slice(0, 60)))"
              ".join(', ')")
# The requests driven while the page is open, so its server panel's counts and its log
# move: as TRAFFIC's steps, over HTTP/1.1.
DASHBOARD_TRAFFIC = [
    ('h1', ('GET', '/items/1', None, 200, None)),
    ('h1', ('POST', '/items', {'name': 'from the dashboard run'}, 201, None)),
    ('h1', ('GET', '/now', None, 200, None)),
]


def parse_size(text):
    """(width, height) of 'WxH', each 64 to 4096."""
    found = re.fullmatch(r'(\d+)x(\d+)', text)
    if not found or not all(64 <= int(v) <= 4096 for v in found.groups()):
        raise argparse.ArgumentTypeError('not a display size WxH (64 to 4096): %r' % text)
    return int(found.group(1)), int(found.group(2))


def parse_args(argv):
    ap = argparse.ArgumentParser(prog='tools/screenshots/screenshots.py',
                                 description=__doc__.split('\n\n')[0])
    ap.add_argument('--image', default=IMAGE, help='the hello_web image (default: %(default)s)')
    ap.add_argument('--no-build', action='store_true', help='do not build the image first')
    ap.add_argument('--out', default=OUT, help='where the PNGs go (default: %(default)s)')
    ap.add_argument('--display', type=parse_size, default=(800, 480),
                    help='the QEMU display, WxH (default: 800x480)')
    ap.add_argument('--interval', type=float, default=0.25,
                    help='seconds between the animation\'s screendumps (default: 0.25)')
    ap.add_argument('--page-width', type=int, default=760,
                    help='the browser\'s width for the error page, in pixels')
    ap.add_argument('--dashboard-width', type=int, default=800,
                    help='the browser\'s width for the dashboard, in pixels')
    ap.add_argument('--dashboard-wait', type=float, default=240,
                    help='seconds for the dashboard\'s panels to fill (default: 240: the '
                    'stability charts need three NTP polls, 64 s apart)')
    ap.add_argument('--max-load', type=float, default=1.0,
                    help='the 1-minute load the lock waits to fall under (default: 1.0)')
    ap.add_argument('--wait', type=float, default=60,
                    help='seconds to wait for the lock and a quiet machine (default: 60)')
    ap.add_argument('--unlocked', action='store_true',
                    help='a draft without the measurement lock, said so in docs/README.md')
    return ap.parse_args(argv)


def drive(traffic, h1_request, h2_requests, pause=lambda: time.sleep(STEP_PAUSE_S)):
    """Runs TRAFFIC: h1_request(method, path, body) and h2_requests([(method, path, body),
    ...]) return (status, body) and [status, ...]. Each status is checked against the one
    wanted. {file: body} of the requests whose body is kept; a RuntimeError on the first
    status that is not the one wanted."""
    kept = {}
    for kind, what in traffic:
        requests = [what] if kind == 'h1' else what
        if kind == 'h1':
            status, body = h1_request(*what[:3])
            got = [status]
            if what[4]:
                kept[what[4]] = body
        else:
            got = h2_requests([r[:3] for r in what])
        for request, status in zip(requests, got):
            if status != request[3]:
                raise RuntimeError('%s %s %s: %r, wanted %d' % (
                    kind, request[0], request[1], status, request[3]))
        pause()
    return kept


class Http1:
    """HTTP/1.1 requests on one kept-alive connection to ADDR's port 80."""

    def __init__(self, addr):
        self.conn = http.client.HTTPConnection(addr, 80, timeout=20)

    def request(self, method, path, body):
        fields = {'Host': HOST, 'Accept': 'text/html'}
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            fields['Content-Type'] = 'application/json'
        self.conn.request(method, path, body=data, headers=fields)
        response = self.conn.getresponse()
        return response.status, response.read().decode('utf-8', 'replace')


class Http2:
    """HTTP/2 requests as streams of one connection to ADDR's port 443, opened at the
    first call. The certificate is checked by its fingerprint, FINGERPRINT(der) against
    WANTED (the one the console printed), on that connection's own handshake: a second
    handshake to fetch it would put a line of its own on the screen."""

    def __init__(self, addr, wanted, fingerprint):
        self.addr, self.wanted, self.fingerprint, self.conn = addr, wanted, fingerprint, None

    def requests(self, batch):
        if self.conn is None:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            context.check_hostname = False
            context.verify_mode = ssl.CERT_NONE  # checked by its fingerprint below
            context.minimum_version = ssl.TLSVersion.TLSv1_3
            context.set_alpn_protocols(['h2'])
            raw = socket.create_connection((self.addr, 443), timeout=20)
            sock = context.wrap_socket(raw)
            got = self.fingerprint(sock.getpeercert(binary_form=True))
            if got != self.wanted:
                raise RuntimeError('the certificate is %s, the console printed %s' %
                                   (got, self.wanted))
            if sock.selected_alpn_protocol() != 'h2':
                raise RuntimeError('ALPN chose %r, not h2' % sock.selected_alpn_protocol())
            self.conn = h2.Connection(sock, HOST)
        streams = []
        for method, path, body in batch:
            fields = [('accept', 'application/json')]
            data = None
            if body is not None:
                data = json.dumps(body).encode()
                fields.append(('content-type', 'application/json'))
            streams.append(self.conn.send(method, path, data, fields))
        statuses = self.conn.wait(streams)
        return [statuses[s] for s in streams]


def build_note(run=subprocess.run):
    """The build the pictures came from: the commit, and whether the tree had changes."""
    head = run(['git', '-C', ROOT, 'rev-parse', '--short=12', 'HEAD'], capture_output=True,
               text=True).stdout.strip()
    dirty = run(['git', '-C', ROOT, 'status', '--porcelain', '--untracked-files=no', '--',
                 '.', ':!examples/hello-web/docs'], capture_output=True, text=True).stdout
    return 'commit %s%s' % (head or 'unknown', ' with uncommitted changes' if dirty else '')


def start_note(locked, load):
    """How the run began, for LOAD_ENV: under the lock or not, and the 1-minute load."""
    return '%s, the 1-minute load %.2f at the start' % (
        'under the measurement lock' if locked else 'a draft without the measurement lock',
        load)


def captions(shots, build, display, page_width, day, sizes, load):
    """docs/README.md: each picture named and captioned, with the build and run it came
    from. SIZES: {file: bytes}; LOAD: the run's lock and load, as a phrase."""
    lines = ['# hello-web screenshots', '',
             'Taken by `tools/screenshots/screenshots.py` (rerun it to retake them) on %s, '
             'from hello_web on %s built at %s: the display at %dx%d under QEMU, the error '
             'pages in a headless browser %d pixels wide; %s. Generated: do not edit by hand.'
             % (day, PRESET, build, display[0], display[1], page_width, load), '']
    for name, _, caption in shots:
        lines += ['- `%s` (%d bytes): %s' % (name, sizes[name], caption)]
    return '\n'.join(lines) + '\n'


def headless_shell():
    """Playwright's headless Chromium shell, the newest installed, or None."""
    shells = sorted(glob.glob(os.path.expanduser(
        '~/.cache/ms-playwright/chromium_headless_shell-*/*/chrome-headless-shell')))
    return shells[-1] if shells else None


def browser():
    """The headless browser's command maker: f(html, png, width, height) -> argv; or None."""
    shell = headless_shell()
    if shell:
        return lambda html, out, w, h: [
            shell, '--no-sandbox', '--hide-scrollbars', '--force-device-scale-factor=1',
            '--window-size=%d,%d' % (w, h), '--screenshot=' + out, 'file://' + html]
    firefox = shutil.which('firefox')
    if firefox:
        return lambda html, out, w, h: [
            firefox, '--headless', '--no-remote', '--profile', tempfile.mkdtemp(),
            '--window-size=%d,%d' % (w, h), '--screenshot', out, 'file://' + html]
    return None


def render_page(make, html, out, width, run=subprocess.run):
    """The page at HTML rendered WIDTH pixels wide, cropped to its content, as the
    picture's (width, height, rgb)."""
    shot = out + '.browser.png'
    done = run(make(html, shot, width, 3000), capture_output=True, text=True, timeout=120)
    if done.returncode != 0 or not os.path.exists(shot):
        raise RuntimeError('the browser did not render %s: %s' % (html, done.stderr[-500:]))
    w, h, rgb = png.read_png(shot)
    os.remove(shot)
    return png.crop(w, h, rgb, png.content_box(w, h, rgb, 12))


def shoot_dashboard(page, url, width, timeout, h1_request, log=print):
    """The dashboard at URL in PAGE (a cdp.Browser): loaded, each of PANELS filled within
    TIMEOUT seconds, DASHBOARD_TRAFFIC driven through H1_REQUEST, then the server panel and
    the log waited on until they show it, and the page taken WIDTH pixels wide as PNG
    bytes. A RuntimeError naming every error the page had (a script exception, a console
    error, a failed or refused request), or the panels not filled."""
    page.attach()
    try:
        page.navigate(url)
        started = time.monotonic()
        page.wait_until(PANELS % LOG_LINES, timeout)
        log('screenshots: the dashboard\'s panels filled in %.1f s; driving its traffic' %
            (time.monotonic() - started))
        server, lines = page.evaluate(
            "[document.getElementById('m').textContent, "
            "document.getElementById('l').children.length]")
        drive(DASHBOARD_TRAFFIC, h1_request, None)
        page.wait_until(
            "({server: document.getElementById('m').textContent != %s, "
            "log: document.getElementById('l').children.length >= %d})"
            % (json.dumps(server), lines + len(DASHBOARD_TRAFFIC)), 20)
    except RuntimeError as e:
        failure = 'the dashboard: %s; its panels: %s' % (e, page.evaluate(PANEL_TEXT))
    else:
        failure = None
    errors = page.errors()
    if errors:
        failure = '%sthe dashboard had %d errors:\n  %s' % (
            failure + '; ' if failure else '', len(errors), '\n  '.join(errors))
    if failure:
        raise RuntimeError(failure)
    return page.screenshot(width)


def save(picture, path, optimizer, log=print):
    """Writes the picture (indexed when it can be) and optimizes it: its size in bytes."""
    kind = png.write_png(path, *picture)
    before, after = png.optimize(path, optimizer)
    log('screenshots: %s %dx%d, %s, %s: %d -> %d bytes' % (
        os.path.basename(path), picture[0], picture[1], 'indexed' if kind == 3 else 'RGB',
        optimizer[0], before, after))
    return after


def console_text(out):
    # The child's stdout shares this file offset. Read a snapshot without seeking:
    # a concurrent append between seek and read could otherwise leave us at EOF.
    return os.pread(out.fileno(), os.fstat(out.fileno()).st_size, 0).decode(
        errors='replace').replace('\r\n', '\n').replace('\r', '\n')


def wait_for(out, pattern, timeout, plain):
    """Waits until the console (SGR codes removed by PLAIN) matches PATTERN: the match."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = re.search(pattern, plain(console_text(out)), re.MULTILINE)
        if found:
            return found
        time.sleep(0.2)
    raise RuntimeError('no console line matching %r in %d s' % (pattern, timeout))


class Recorder(threading.Thread):
    """Takes a screendump into TMP every INTERVAL seconds, through DUMP(path), until
    stopped: `frames` holds (monotonic time, path) of each."""

    def __init__(self, dump, tmp, interval):
        super().__init__(daemon=True)
        self.dump, self.tmp, self.interval = dump, tmp, interval
        self.frames = []
        self.done = threading.Event()
        self.failure = None

    def run(self):
        while not self.done.is_set():
            at = time.monotonic()
            path = os.path.join(self.tmp, 'frame-%04d.ppm' % len(self.frames))
            try:
                self.dump(path)
            except OSError as e:
                self.failure = e
                return
            self.frames.append((at, path))
            self.done.wait(max(0.0, at + self.interval - time.monotonic()))

    def stop(self):
        self.done.set()
        self.join()
        if self.failure:
            raise RuntimeError('a screendump failed: %s' % self.failure)


def frame_speeds(times, traffic):
    """Each frame's playback speed, and the final picture's: BOOT_SPEED for the frames
    taken before TRAFFIC (when the traffic started), PLAYBACK_SPEED from it on."""
    return [BOOT_SPEED if t < traffic else PLAYBACK_SPEED for t in times] + [PLAYBACK_SPEED]


def frame_delays(times, end, last_cs, speeds):
    """Each frame's display time in centiseconds: until the next frame (the last real one
    until END) divided by its speed in SPEEDS, and LAST_CS for the final picture, the
    pause before the loop."""
    stamps = list(times) + [end]
    return [max(1, round((b - a) * 100 / speed))
            for a, b, speed in zip(stamps, stamps[1:], speeds)] + [last_cs]


def animation_frames(pictures, delays, speeds, last_cs):
    """gif.frames_of's frames, each wait with nothing changing capped at IDLE_CAP_CS of
    the run's time at its frame's speed, and the final frame held LAST_CS whether or not
    it merged with the one before (an unchanged screen at the end would otherwise take
    the idle cap)."""
    caps = [max(1, IDLE_CAP_CS // speed) for speed in speeds]
    colors, frames = gif.frames_of(pictures, delays, caps)
    frames[-1] = (frames[-1][0], last_cs)
    return colors, frames


def boot(lab, args, plain, tmp, shell):
    """One boot of the image: its frames from the display's first picture through
    TRAFFIC, the quiet screen's last picture, the bodies kept and the dashboard's PNG
    (taken by SHELL, the headless Chromium shell, as shoot_dashboard does), or None when the console
    has no line for NTP's first adjustment (the move to NTP's time is in the pictures: boot
    again)."""
    out = lab.qemu_run.output_file()
    display = 'VGA,xres=%d,yres=%d' % args.display
    guest = subprocess.Popen(lab.boot_command(args.image, 'x86_64', tmp, display), stdout=out,
                             stderr=subprocess.STDOUT)
    recorder = Recorder(lambda path: lab.monitor(tmp, 'screendump ' + path), tmp,
                        args.interval)
    try:
        # From the grid's first picture (the firmware's screen before it is not the log).
        wait_for(out, r'^display: \d+x\d+, \d+ columns', 30, plain)
        recorder.start()
        # hello.cpp passes web::mdns: the ready line names vtr.local, which may come before
        # the lease (DHCP's first message waits a random delay).
        addr = wait_for(out, r' dhcp address (192\.168\.100\.\d+),', 60, plain).group(1)
        # NTP set the clock: the log's lines show UTC from then on.
        wait_for(out, r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} ', 60, plain)
        # NTP's first adjustment after the RTC's time (host_events::ntp_adjusted; mirrored in
        # hello_qemu_test.py's MOVED_LINE).
        if not re.search(r" I ntp  clock moved from the RTC's time to NTP's by ",
                         plain(console_text(out))):
            recorder.stop()
            return None
        print('screenshots: %s ready, its clock on NTP\'s time; driving the traffic' % addr)
        seen = lab.self_signed_check.identity(console_text(out))
        if seen is None:
            raise RuntimeError('no certificate printed on the console')
        secure = Http2(addr, seen[0], lab.self_signed_check.fingerprint_of)
        traffic = time.monotonic()
        kept = drive(TRAFFIC, Http1(addr).request, secure.requests)
        ppm = os.path.join(tmp, 'screen.ppm')
        for _ in range(10):
            time.sleep(1.2)  # past a status line refresh (1 s)
            before = console_text(out)
            if recorder.is_alive():
                recorder.stop()
            ended = time.monotonic()
            lab.monitor(tmp, 'screendump ' + ppm)
            if console_text(out) == before:
                break
        else:
            raise RuntimeError('the console never went quiet for a screendump')
        # The display is taken: the browser's own requests may scroll the log from here.
        with cdp.Browser(shell, args.dashboard_width, 600, os.path.join(tmp, 'profile')) as page:
            kept['dashboard'] = shoot_dashboard(page, 'http://%s/' % addr, args.dashboard_width,
                                                args.dashboard_wait, Http1(addr).request)
        return {'kept': kept, 'frames': recorder.frames, 'end': ended, 'last': ppm,
                'traffic': traffic}
    except (RuntimeError, OSError) as e:
        log = os.path.join(tmp, 'console.log')
        with open(log, 'w') as f:
            f.write(console_text(out))
        raise RuntimeError('%s (the console: %s)' % (e, log)) from e
    finally:
        recorder.done.set()
        guest.kill()
        guest.wait()


def write_animation(run, path, log=print):
    """The GIF of a boot's frames and its last picture: its size in bytes. Refuses one
    over MAX_GIF_BYTES (a longer --interval takes fewer frames)."""
    pictures = [png.read_ppm(p) for _, p in run['frames']] + [png.read_ppm(run['last'])]
    times = [t for t, _ in run['frames']]
    speeds = frame_speeds(times, run['traffic'])
    delays = frame_delays(times, run['end'], LAST_FRAME_CS, speeds)
    colors, frames = animation_frames(pictures, delays, speeds, LAST_FRAME_CS)
    data = gif.encode(pictures[0][0], pictures[0][1], colors, frames)
    if len(data) > MAX_GIF_BYTES:
        raise RuntimeError('the animation is %d bytes, over %d: take frames less often' %
                           (len(data), MAX_GIF_BYTES))
    with open(path, 'wb') as f:
        f.write(data)
    log('screenshots: %s %dx%d, %d screendumps as %d frames, %d colors: %d bytes' % (
        os.path.basename(path), pictures[0][0], pictures[0][1], len(pictures), len(frames),
        len(colors), len(data)))
    return len(data)


def take(args, optimizer):
    """Boots the image in the lab (again while the console lacks NTP's first adjustment, up
    to ATTEMPTS times), drives TRAFFIC and writes the pictures: {file: bytes}."""
    sys.path.insert(0, os.path.join(ROOT, 'examples', 'hello-web', 'tests'))
    import hello_qemu_test as lab  # the lab's helpers, its netns, ntp_peer and qemu_run
    st = lab.qemu_run.screen_text_module()
    plain = lambda text: st.SGR.sub('', text)  # noqa: E731
    make, shell = browser(), headless_shell()
    if shell is None:
        raise RuntimeError('no headless Chromium shell (the dashboard is driven over its '
                           'DevTools pipe): `npx playwright install chromium`')
    lab.netns.reexec_in_netns(mount=True)
    lab.netns.setup_tap('tap0', lab.HOST_ADDR + '/24')
    lab.ntp_peer.own_run_chrony()
    peer = lab.ntp_peer.Chronyd(lab.HOST_ADDR, '192.168.100.0/24')
    dns = lab.netns.Dnsmasq('tap0', dns_port=53, extra=[
        # --filter-AAAA answers the image's AAAA query (asked first) with no data: dnsmasq
        # 2.91 otherwise refuses it, with no upstream, and the log shows a server failure.
        '--no-resolv', '--no-hosts', '--host-record=pool.ntp.org,' + lab.HOST_ADDR,
        '--dhcp-option=option:dns-server,' + lab.HOST_ADDR, '--filter-AAAA'])
    try:
        for attempt in range(ATTEMPTS):
            tmp = tempfile.mkdtemp(prefix='vtr-shots-')
            run = boot(lab, args, plain, tmp, shell)
            if run:
                break
            print('screenshots: no line for NTP\'s first adjustment: booting again')
        else:
            raise RuntimeError('no line for NTP\'s first adjustment in each of %d boots'
                               % ATTEMPTS)
    finally:
        dns.stop()
        peer.stop()
    os.makedirs(args.out, exist_ok=True)
    sizes = {}
    for name, source, _ in SHOTS:
        target = os.path.join(args.out, name)
        if source == 'animation':
            sizes[name] = write_animation(run, target)
            continue
        if source == 'display':
            picture = png.read_ppm(run['last'])
        elif source == 'dashboard':
            shot = os.path.join(tmp, name)
            with open(shot, 'wb') as f:
                f.write(run['kept'][source])
            w, h, rgb = png.read_png(shot)
            picture = png.crop(w, h, rgb, png.content_box(w, h, rgb, 12))
        else:
            html = os.path.join(tmp, source)
            with open(html, 'w') as f:
                f.write(run['kept'][source])
            picture = render_page(make, html, os.path.join(tmp, name), args.page_width)
        sizes[name] = save(picture, target, optimizer)
    return sizes


def locked_run(argv, args, run=subprocess.run):
    """Runs the script again (ARGV with --no-build) holding the measurement lock, LOAD_ENV
    naming the load the lock saw: its exit status, or EX_TEMPFAIL when the machine did not
    get quiet within --wait."""
    try:
        with perf_lock.measuring('hello-web screenshots', args.max_load, args.wait) as info:
            env = dict(os.environ, **{LOAD_ENV: start_note(True, info['load_start'])})
            return run([sys.executable, os.path.abspath(__file__)] + list(argv) +
                       ['--no-build'], env=env).returncode
    except perf_lock.Busy as e:
        print('screenshots: refused, the machine is not quiet (retake in a quiet window; '
              '--unlocked takes a draft): %s' % e, file=sys.stderr)
        return perf_lock.EX_TEMPFAIL


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    args = parse_args(argv)
    optimizer = png.find_optimizer()
    if optimizer is None:
        sys.exit('screenshots: no PNG optimizer (oxipng, zopflipng or optipng): '
                 'tools/README.md says how to install oxipng')
    if not args.no_build and os.environ.get('VTR_IN_NETNS') != '1':
        subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'build',
                        '-p', PRESET, 'hello_web'], check=True)
    note = build_note()  # before the namespace: git there sees another owner
    os.environ.setdefault('VTR_SHOTS_BUILD', note)
    if LOAD_ENV not in os.environ:
        if not args.unlocked:
            sys.exit(locked_run(argv, args))
        os.environ[LOAD_ENV] = start_note(False, perf_lock.load())
    try:
        sizes = take(args, optimizer)
    except RuntimeError as e:
        sys.exit('screenshots FAILED: %s' % e)
    day = datetime.date.today().isoformat()
    load = '%s and %.2f at the end' % (os.environ[LOAD_ENV], perf_lock.load())
    text = captions(SHOTS, os.environ['VTR_SHOTS_BUILD'], args.display, args.page_width, day,
                    sizes, load)
    with open(os.path.join(args.out, 'README.md'), 'w') as f:
        f.write(text)
    print('screenshots: wrote %s' % ', '.join(os.path.join(args.out, n) for n in sizes))


if __name__ == '__main__':
    main()
