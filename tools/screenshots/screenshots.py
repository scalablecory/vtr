#!/usr/bin/env python3
"""Takes hello-web's screenshots (showcases/hello-web.md, the website) from the booted
image, not drawn: the event log on the QEMU display (an animated GIF from boot through the traffic,
and its last frame as a PNG), the error page for GET /fail and /fail/plain as a headless browser
shows it, and the dashboard at GET / live in headless Chromium. Writes them under
examples/hello-web/docs/ with docs/README.md captioning each with what it shows and the build it
came from.

usage: tools/screenshots/screenshots.py [--image IMG] [--no-build] [--out DIR]
                                        [--display WxH] [--interval S] [--page-width PX]
                                        [--dashboard-width PX] [--dashboard-wait S]
                                        [--live-net | --live-ntp | --lan-tap IFACE]
                                        [--recording]

--recording takes the event log alone (the GIF, its last frame and the JSON files), for a
machine without Playwright's Chromium: docs/README.md keeps the lines of the other
pictures and says of which run they are.

The showcase's captures use --live-net (live_net.py): one boot on QEMU's user-mode
network, NAT through the host's own connection, with host forwards for the driven HTTP/1.1,
HTTP/2 and HTTP/3; no namespace, dnsmasq, chronyd, relay or netem. The guest resolves
pool.ntp.org and time.home.arpa through QEMU's DNS forwarder (the host's resolver) and
queries their real servers; the ordinary NTP poll schedule bounds the pool traffic. It
refuses before booting unless both names resolve on the host, and after the traffic unless
time.home.arpa and two pool sources had replies accepted. ntp-capture.json records the
provenance and the final /ntp, LAN addresses redacted.

--live-ntp resolves three pool addresses and time.home.arpa on the host and relays the NTP
packets byte for byte into the isolated lab (live_ntp.py: at most 16 requests per peer, 1.5
s apart, within 10 minutes); DHCP and mDNS stay in the lab. --lan-tap IFACE uses an
existing TAP bridged onto the physical LAN (real DHCP, DNS, mDNS and NTP), which a wired
bridge normally needs; this tool never changes host interfaces or routing. Both boot once.
Never invoke a live mode from development tests: fixture mode, the default, sends no
production NTP traffic.

To retake fixtures (after a change to the event log's lines or colors, the status line, the error
page, the dashboard, the routes): run it with no arguments (about five minutes, most of it the
dashboard's stability charts waiting on NTP), look at the pictures, and commit them with
docs/README.md. It builds hello_web on kvm-x86_64 (--image IMG and --no-build use an image already
built), then takes the measurement lock (tools/perf/lock.py: the 1-minute load under --max-load,
1.0, and no build running, waiting up to --wait seconds, 60, else it refuses with exit 75; the lead
takes the set in a quiet window, `measure` skill): the request times on the log are the machine's,
so a run under load shows them slow and uneven. docs/README.md records the load at the start and the
end. --unlocked takes a draft without the lock, and docs/README.md says so: such a set is for
looking at, not for committing. Then in an unprivileged network namespace (the lab of
examples/hello-web/tests/hello_qemu_test.py: dnsmasq's lease and DNS, chronyd as pool.ntp.org, and
as time.home.arpa at a second address, LOCAL_NTP_ADDR, so the log has no DNS failure for it, and
netem's LAB_DELAY_MS on the link) or on the live mode's network, it boots it under QEMU with
`VGA,xres=W,yres=H` (--display, 1280x800 by default: hello.cpp's web::zoned_display at scale 1, its
waterfall and three zones with room for a dozen lines in the Web zone; an image with text_grid's log
there has 50 rows). The live log's /log stream is held open through the traffic (HeldStream), an
operation in flight beside the requests, and with a browser the dashboard is open through the
traffic (held_dashboard), so the display marks its requests "you". From the display's first picture
it takes a QMP screendump every --interval seconds (0.33) during TRAFFIC, every --boot-interval (1)
before it and every --settle-interval (5) after it, while NTP converges (pacing: MAX_GIF_BYTES holds
about 50 frames). It waits for NTP's first adjustment, logged as the clock moving from the RTC's
time to NTP's (by a step or a slew: QEMU's RTC follows the host's clock, so it is usually a slew).
It then drives TRAFFIC; live modes wait for distinct-server queries and ensemble acquisition and
refinement after the HTTP requests, before taking their final pictures. TRAFFIC is HTTP/1.1 on port
80 and HTTP/2 on port 443 alternating, the HTTP/2 requests on one connection (one handshake line,
then its requests), with HTTP/3 GETs on UDP 443 among them (aioquic's client,
examples/hello-web/tests/h3_client.py, a QUIC connection a step; without aioquic's Python a run
whose traffic has HTTP/3 steps refuses before booting, http3_interpreter), JSON GETs and POSTs, a
404, a 400 and the two failing routes. Then recording.py's FINALE: a few requests of every kind,
HTTP/1.1 over TLS among them, over new connections that stay open while, the console quiet, the last
screendump is taken. A recording that shows a public address of the connection it was taken on is
refused (recording.check_addresses). Then each failing route's page (fetched as text/html during the
traffic) rendered by headless Chromium (Playwright's, in ~/.cache/ms-playwright) or else
`firefox --headless` at --page-width pixels, cropped to its content. Last, the dashboard: GET /
loaded live in headless Chromium (driven over its DevTools pipe, cdp.py) --dashboard-width pixels
wide, waited on until the page's script has filled each panel (PANELS: the clock, the NTP sources,
both stability charts, the server panel, the operations' zones and LOG_LINES lines of the log over
SSE; up to --dashboard-wait seconds, 360: the charts need regularly spaced phase measurements), then
DASHBOARD_TRAFFIC driven until the server panel and the log show it, and the page taken whole. Any
script exception, console error, failed request or status of 400 or more on the page fails the run,
naming each.

The GIF is written by gif.py, exact (the screen's colors are its color table), each frame
the rectangle that changed, played faster than the run took (PLAYBACK_SPEED during driven
HTTP, BOOT_SPEED during boot and later convergence), a wait with nothing changing at
most IDLE_CAP_CS of
the run's time,
the last frame held LAST_FRAME_CS, looping; over MAX_GIF_BYTES it refuses (take frames
less often). Every PNG is written indexed when it has at most 256 colors, then optimized
losslessly by the first of oxipng, zopflipng and optipng found (tools/README.md says how
to get oxipng); with none the run refuses before booting. Needs chronyd, dnsmasq, KVM and
QEMU (as hello_web_qemu does), and Playwright's headless Chromium shell for the dashboard. Its
tests: tools/tests/test_screenshots.py, test_screenshots_png.py, test_screenshots_gif.py,
test_screenshots_h2.py, test_screenshots_cdp.py, test_screenshots_dashboard.py,
test_screenshots_live_ntp.py, test_screenshots_live_net.py and test_screenshots_recording.py (on
fixtures; no QEMU run).
"""
import argparse
import contextlib
import datetime
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import http.client
import json

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path[:0] = [HERE, os.path.join(ROOT, 'examples', 'hello-web', 'tests')]
import hello_lab as lab  # noqa: E402
import qemu_run  # noqa: E402  (hello_lab finds it)
import self_signed_check  # noqa: E402
import cdp  # noqa: E402
import gif  # noqa: E402
import clients  # noqa: E402
from clients import HeldStream, Http1, Http2, Http3, Https1  # noqa: E402
import h3_fetch  # noqa: E402  (examples/hello-web/tests: aioquic's client, as hello_qemu_test)
import png  # noqa: E402
import importlib.util  # noqa: E402
import live_net  # noqa: E402
import live_ntp  # noqa: E402
import recording  # noqa: E402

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
# Seconds between the traffic's steps: each line scrolls in on a frame of its own.
STEP_PAUSE_S = 0.4
# The lab link's added round trip, in ms: netem's delay on tap0 toward the image, as a
# client one wide-area hop away sees it. On the lab's LAN every exchange (a request, a
# handshake, a lookup, an NTP query) ends in microseconds and draws as a mark; at this delay
# handshakes, lookups and queries last long enough to be seen in flight together. The
# showcase's captions say so.
LAB_DELAY_MS = 150
ATTEMPTS = 2  # boots, again when the first adjustment's line is missing from the console
# The console's `display:` line of the run, beside the pictures: the site's reader takes the
# screen's lanes, zones and code corner from it (screen_text.py's zoned_shape, zoned_code).
DISPLAY_LINE = 'display-line.txt'
# The line whole (text_grid's `display: WxH, N columns ...`, or web::zoned_display's
# `zoned`), once its end has come.
DISPLAY_SHOWN = r'^(display: \d+x\d+, (?:\d+ columns|zoned)[^\n]*)\n'
# The animation plays this many times faster than the run took (the owner, 2026-12-15):
# boot and background NTP convergence at BOOT_SPEED, driven HTTP at PLAYBACK_SPEED.
BOOT_SPEED = 4
PLAYBACK_SPEED = 2
LAST_FRAME_CS = 300  # the pause on the last frame before the animation loops, uncapped
# The longest a wait with nothing changing plays, in the run's time: divided by the
# frame's speed, as its delay is.
IDLE_CAP_CS = 100
MAX_GIF_BYTES = 1_000_000
# The most colors one picture of the event log's text grid has (its palette is the
# console's 16); firmware_frames drops leading pictures with more, unless their top-left
# pixel is the last picture's (the zoned display's status bar, drawn anti-aliased in more).
GRID_MAX_COLORS = 16

# The traffic, in order: ('h1', request) is one HTTP/1.1 request on a kept-alive
# connection to port 80; ('h2', [request, ...]) sends its requests at once as streams of
# the one HTTP/2 connection to port 443 (opened at the first such step) and waits for all
# of them; ('h3', [request, ...]) sends its GETs at once on a QUIC connection of its own
# to UDP port 443 (Http3). A request is (method, path, JSON body or None, the status
# wanted, the file its body is saved as or None).
TRAFFIC = [
    ('h1', ('GET', '/', None, 200, None)),
    ('h2', [('GET', '/items/1', None, 200, None), ('GET', '/items/2', None, 200, None)]),
    ('h1', ('POST', '/items', {'name': 'over HTTP/1.1'}, 201, None)),
    ('h3', [('GET', '/items/1', None, 200, None), ('GET', '/now', None, 200, None)]),
    ('h2', [('GET', '/now', None, 200, None), ('GET', '/items/9', None, 404, None)]),
    ('h1', ('GET', '/items/3', None, 200, None)),
    ('h2', [('POST', '/items', {'name': 'over HTTP/2'}, 201, None)]),
    ('h1', ('GET', '/fail', None, 500, 'fail.html')),
    ('h2', [('GET', '/items/4', None, 200, None), ('GET', '/ntp', None, 200, None),
            ('GET', '/cert', None, 200, None)]),
    ('h3', [('GET', '/items/2', None, 200, None), ('GET', '/items/99', None, 404, None),
            ('GET', '/metrics', None, 200, None)]),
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
     'The event log\'s operations on the QEMU display from boot (web::zoned_display): the '
     'status bar (address, uptime then UTC, NTP stratum and offset, the operations in '
     'flight, the core\'s busy share and the requests served), the waterfall of the last '
     'seconds in four lanes, HTTP, TLS, NET and OTHER (DNS, mDNS, DHCP, NTP and the '
     'boot), a bar per operation in its subsystem\'s colour, and the Web, Network and Time '
     'zones of lines '
     'that evolve, a ring while live, a check, a cross or a dash at the end, the '
     'duration ticking, with a QR code in the Time zone\'s corner for http:// and the '
     'leased address (blank until the lease; under QEMU\'s NAT that is the guest\'s own '
     '10.0.2.15, which the host reaches only through its forwards). The first screen is '
     'the boot\'s timeline in the Web zone\'s BOOT rows: the '
     'platform ready with its memory, the NIC up and the listeners, each at its own '
     'instant, then the address and the clock. Then the lease, mDNS\'s probes and '
     'announcements, DNS and NTP, the '
     'times stamped ~ from the RTC until the clock moves to NTP\'s; in live mode, '
     'hostname resolution, per-server queries, ensemble acquisition and later '
     'refinement; HTTP starts after the first clock adjustment, before refinement. Boot '
     'and background convergence play at 4x, driven HTTP at 2x. The live log\'s streams '
     'stay open through the traffic, pinned live at the Web zone\'s foot; the Network '
     'zone holds a live line per open connection, its protocol and requests so far, and '
     'the Time zone ten whole lines of NTP\'s queries and clock changes; three clients '
     'at once: HTTP/1.1, HTTP/2 on one TLS connection (one handshake, then its requests) '
     'and HTTP/3 over QUIC, JSON GETs and POSTs, a 404, a 400, and the two failing routes '
     'with a cross. Each connection is an operation with its handshake and requests under '
     'it, HTTP/3\'s QUIC connections too, whose requests end when their FIN went; a strip at '
     'the left edge marks the newest request\'s chain, the connection it runs under and '
     'what runs under it; a request on the native stack says "acked at" when the client\'s '
     'acknowledgment reached its last byte, and the live log\'s stream says "streaming" '
     'while it lasts. The dashboard is open in a browser through the traffic, and its '
     'live-log stream\'s row says "you" at its label\'s end. It ends with a '
     'few requests of each kind over new connections, '
     'HTTP/1.1 in plain text and over TLS, HTTP/2 and HTTP/3, the connections and a live '
     'log still open in the last frame. {network}'),
    ('event-log.png', 'display',
     'The animation\'s last frame, for places that do not animate.'),
    ('error-page-fail.png', 'fail.html',
     'GET /fail with web::error_page{}: the exception and the one it was thrown while '
     'handling, then the calls that led to each, hello.cpp\'s with their source lines.'),
    ('error-page-fail-plain.png', 'fail-plain.html',
     'GET /fail/plain: an exception of the application\'s own type, its what() with <, & '
     'and " escaped, and the calls that led to its throw.'),
    ('dashboard.png', 'dashboard',
     'GET / in headless Chromium after the traffic: the dashboard\'s clock and NTP sources '
     'from /ntp, the clock\'s stability (ADEV, MDEV and TDEV) from /stability, the server '
     'panel from /metrics.js and /metrics, the operations panel from /waterfall.js (the '
     'display\'s lanes and Web, Network and Time zones, drawn from the log\'s lines, the '
     'page\'s own requests marked "you" by the tag it adds to each), and the live log '
     'streamed over SSE from /log, coloured from the theme, each panel filled by the '
     'page\'s own script.'),
]

# The dashboard's panels, each true once the page's script has filled it from its route
# (dashboard.html, metrics.js, log.js, waterfall.js, zones.js): a panel the script marked
# stale is not filled; the stability charts are filled once each has a point (a circle: the
# first estimate is one averaging time, whose line has no length); the operations once
# zones.js has written its zones' headers.
PANELS = '''(() => {
const $ = i => document.getElementById(i), fresh = i => $(i).className == '';
return {
 clock: fresh('clock') && !/^(\\u2026|no time yet)/.test($('c').textContent.trim()),
 ntp: fresh('ntp') && $('s').querySelectorAll('td').length > 0,
 stability: fresh('stab') && $('t').textContent != '' &&
   !!$('a').querySelector('circle') && !!$('d').querySelector('circle'),
 server: fresh('srv') && $('u').textContent != '' && $('m').rows.length > 0,
 operations: $('z2').textContent.startsWith('Time'),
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
    ap.add_argument('--display', type=parse_size, default=(1280, 800),
                    help='the QEMU display, WxH (default: 1280x800)')
    ap.add_argument('--interval', type=float, default=0.33,
                    help='seconds between the animation\'s screendumps during the traffic '
                    '(default: 0.33)')
    ap.add_argument('--boot-interval', type=float, default=1.0,
                    help='seconds between them before the traffic (default: 1)')
    ap.add_argument('--settle-interval', type=float, default=5.0,
                    help='seconds between them after the traffic (default: 5)')
    ap.add_argument('--page-width', type=int, default=760,
                    help='the browser\'s width for the error page, in pixels')
    ap.add_argument('--dashboard-width', type=int, default=800,
                    help='the browser\'s width for the dashboard, in pixels')
    ap.add_argument('--dashboard-wait', type=float, default=360,
                    help='seconds for the dashboard\'s panels to fill (default: 360: '
                    'stability requires regularly spaced real measurements)')
    ap.add_argument('--max-load', type=float, default=1.0,
                    help='the 1-minute load the lock waits to fall under (default: 1.0)')
    ap.add_argument('--wait', type=float, default=60,
                    help='seconds to wait for the lock and a quiet machine (default: 60)')
    ap.add_argument('--unlocked', action='store_true',
                    help='a draft without the measurement lock, said so in docs/README.md')
    ap.add_argument('--quick-png', action='store_true',
                    help='use balanced lossless PNG compression, still verifying every pixel')
    ap.add_argument('--recording', action='store_true',
                    help='the event log alone: no error pages, no dashboard, no browser')
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--live-ntp', action='store_true',
                      help='real pool + time.home.arpa, bounded relays; opt-in capture mode')
    mode.add_argument('--lan-tap', metavar='IFACE',
                      help='preconfigured LAN TAP: real DHCP, DNS, mDNS and NTP; one boot')
    mode.add_argument('--live-net', action='store_true',
                      help='the live network through QEMU\'s user-mode NAT: real DNS and NTP, '
                      'no lab or added delay; one boot (live_net.py)')
    return ap.parse_args(argv)


def drive(traffic, h1_request, h2_requests, h3_requests=None,
          pause=lambda: time.sleep(STEP_PAUSE_S), h1s_request=None, hold=None):
    """Runs TRAFFIC: h1_request(method, path, body) returns (status, body), and h1s_request
    the same over TLS; h2_requests([(method, path, body), ...]) and h3_requests (the same)
    return [status, ...]; hold(path) opens an event stream, or raises.
    Each status is checked against the one wanted. {file: body} of the requests whose body
    is kept; a RuntimeError on the first status that is not the one wanted."""
    kept = {}
    single = {'h1': h1_request, 'h1s': h1s_request}
    batches = {'h2': h2_requests, 'h3': h3_requests}
    for kind, what in traffic:
        requests = [what] if kind in single else what
        if kind == 'hold':
            hold(what)
            requests = got = []
        elif kind in single:
            status, body = single[kind](*what[:3])
            got = [status]
            if what[4]:
                kept[what[4]] = body
        else:
            got = batches[kind]([r[:3] for r in what])
        for request, status in zip(requests, got):
            if status != request[3]:
                raise RuntimeError('%s %s %s: %r, wanted %d' % (
                    kind, request[0], request[1], status, request[3]))
        pause()
    return kept


def drive_together(traffic, h1_request, h2_requests, h3_requests):
    """Runs TRAFFIC's HTTP/1.1, HTTP/2 and HTTP/3 steps as three clients at once, a thread
    each, every client's steps in TRAFFIC's order and checked as drive checks them: the
    operations of the three are in flight together. {file: body} of all the kept bodies;
    once every client ended, the first client's error, if any, is raised."""
    kept, errors = {}, []

    def client(steps):
        try:
            kept.update(drive(steps, h1_request, h2_requests, h3_requests))
        except Exception as e:  # raised below, once the other clients ended
            errors.append(e)

    clients = [threading.Thread(target=client, args=(steps,)) for steps in
               ([step for step in traffic if step[0] == kind] for kind in ('h1', 'h2', 'h3'))
               if steps]
    for c in clients:
        c.start()
    for c in clients:
        c.join()
    if errors:
        raise errors[0]
    return kept


def delay_link(sh, device='tap0', delay_ms=LAB_DELAY_MS):
    """Adds DELAY_MS to every packet DEVICE sends (netem as its root queue), through SH
    (netns.sh's form: the command's words)."""
    sh('tc', 'qdisc', 'add', 'dev', device, 'root', 'netem', 'delay', '%dms' % delay_ms)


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


def captions(shots, build, display, page_width, day, sizes, load, mode='fixture'):
    """docs/README.md: each picture named and captioned, with the build and run it came
    from, a caption's {network} the network of MODE (live_net.network). SIZES: {file:
    bytes}; LOAD: the run's lock and load, as a phrase; PAGE_WIDTH None: no error pages."""
    pages = '' if page_width is None else (
        ', the error pages in a headless browser %d pixels wide' % page_width)
    lines = ['# hello-web screenshots', '',
             'Taken by `tools/screenshots/screenshots.py` (rerun it to retake them) on %s, '
             'from hello_web on %s built at %s: the display at %dx%d under QEMU%s; %s. '
             'Generated: do not edit by hand.'
             % (day, PRESET, build, display[0], display[1], pages, load), '']
    for name, _, caption in shots:
        lines += ['- `%s` (%d bytes): %s' % (name, sizes[name], caption.replace(
            '{network}', live_net.network(mode, LAB_DELAY_MS)))]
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
        # The log panel keeps its last 200 lines (log.js), so a full one shows the traffic
        # by its last line changing, not by its count.
        server, last = page.evaluate(
            "[document.getElementById('m').textContent, "
            "(document.getElementById('l').lastElementChild || {}).textContent || '']")
        drive(DASHBOARD_TRAFFIC, h1_request, None)
        page.wait_until(
            "({server: document.getElementById('m').textContent != %s, "
            "log: ((document.getElementById('l').lastElementChild || {}).textContent || '')"
            " != %s})" % (json.dumps(server), json.dumps(last)), 20)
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


# The held dashboard's tagged stream is open (log.js's `feed`, an EventSource: 1 is OPEN).
HELD_OPEN = "({stream: typeof feed == 'object' && feed.readyState == 1})"


@contextlib.contextmanager
def held_dashboard(shell, width, profile, url, timeout):
    """The dashboard at URL open in a headless Chromium of its own (SHELL, PROFILE) while the
    block runs, its /log stream (tagged, as all its requests) open within TIMEOUT seconds, so
    the display marks the page's requests "you" in the animation. Its own page, so the
    dashboard's picture (shoot_dashboard) counts no error of this one."""
    with cdp.Browser(shell, width, 600, profile) as page:
        page.attach()
        page.navigate(url)
        page.wait_until(HELD_OPEN, timeout)
        yield page


def save(picture, path, optimizer, log=print, fast=False):
    """Writes the picture (indexed when it can be) and optimizes it: its size in bytes."""
    kind = png.write_png(path, *picture)
    before, after = png.optimize(path, optimizer, fast=fast)
    log('screenshots: %s %dx%d, %s, %s: %d -> %d bytes' % (
        os.path.basename(path), picture[0], picture[1], 'indexed' if kind == 3 else 'RGB',
        optimizer[0], before, after))
    return after


def wait_for(out, pattern, timeout):
    """Waits until the console matches PATTERN: the match."""
    found = lab.wait_console(out, pattern, timeout)
    if not found:
        raise RuntimeError('no console line matching %r in %d s' % (pattern, timeout))
    return found


class Recorder(threading.Thread):
    """Takes a screendump into TMP every INTERVAL seconds, through DUMP(path), until
    stopped: `frames` holds (monotonic time, path) of each."""

    def __init__(self, dump, tmp, interval):
        super().__init__(daemon=True)
        self.dump, self.tmp, self.interval = dump, tmp, interval
        self.frames = []
        self.done = threading.Event()
        self.woken = threading.Event()  # set by pace and stop: a wait ends early
        self.failure = None

    def run(self):
        while not self.done.is_set():
            at = time.monotonic()
            path = os.path.join(self.tmp, 'frame-%04d.ppm' % len(self.frames))
            try:
                self.dump(path)
            except (OSError, RuntimeError) as e:
                self.failure = e
                return
            self.frames.append((at, path))
            self.woken.wait(max(0.0, at + self.interval - time.monotonic()))
            self.woken.clear()

    def pace(self, interval):
        """Takes one now, and from then on one every INTERVAL seconds."""
        self.interval = interval
        self.woken.set()

    def stop(self):
        self.done.set()
        self.woken.set()
        self.join()
        if self.failure:
            raise RuntimeError('a screendump failed: %s' % self.failure)


def frame_speeds(times, traffic, traffic_end=None, finale=None):
    """Traffic and all from FINALE on play at PLAYBACK_SPEED; boot and the convergence
    between the two at BOOT_SPEED."""
    return [PLAYBACK_SPEED if t >= traffic and (traffic_end is None or t < traffic_end)
            or finale is not None and t >= finale
            else BOOT_SPEED for t in times] + [PLAYBACK_SPEED]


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


def live(args):
    """Whether ARGS take the pictures on a real network (any of the three live modes)."""
    return bool(args.live_ntp or args.lan_tap or args.live_net)


def pacing(args, phase):
    """Seconds between screendumps in PHASE ('boot', 'traffic' or 'settle'): ARGS'
    --boot-interval, --interval or --settle-interval. Every frame costs about as much (the
    waterfall and the status bar change on each, so its box is most of the screen), so
    MAX_GIF_BYTES bounds their number: the traffic gets them most often."""
    return {'boot': args.boot_interval, 'traffic': args.interval,
            'settle': args.settle_interval}[phase]


def drive_before_ensemble(out, args, addr, secure, quic, port=80, recorder=None,
                          traffic_done=lambda: None):
    """Drive ready HTTP services before waiting for the final NTP ensemble picture: the
    HTTP/1.1 client and the held streams to ADDR's PORT, SECURE's and QUIC's requests;
    RECORDER (a Recorder) at the traffic's pacing, then at the settling's. TRAFFIC_DONE is
    called once the traffic and its streams have ended, before the settling."""
    if recorder:
        recorder.interval = pacing(args, 'traffic')
    traffic = time.monotonic()
    first_request = None
    first_response = None
    client = Http1(addr, port)

    def request(*params):
        nonlocal first_request, first_response
        if first_request is None:
            first_request = time.monotonic()
        response = client.request(*params)
        if first_response is None:
            first_response = time.monotonic()
        return response

    # The live log's stream stays open through the traffic, and a second one through its
    # second half: operations in flight the whole time beside the requests (on a zoned
    # display, live lines pinned at the foot, and their bars growing in the waterfall).
    # Each half's HTTP/1.1, HTTP/2 and HTTP/3 clients run at once (drive_together).
    half = len(TRAFFIC) // 2
    with HeldStream(addr, '/log', port=port):
        kept = drive_together(TRAFFIC[:half], request, secure.requests, quic.requests)
        with HeldStream(addr, '/log', port=port):
            kept.update(drive_together(TRAFFIC[half:], request, secure.requests,
                                       quic.requests))
    traffic_end = time.monotonic()
    traffic_done()
    if recorder:
        recorder.interval = pacing(args, 'settle')
    if live(args):
        wait_for(out, r' ntp  ensemble acquired: ', 120)
        wait_for(out, r' ntp  ensemble refined: ', 180)
        # A query's start line (web-host's event_log.hpp: "query {server}").
        queried = set(re.findall(r' ntp  > #\d+ query (\S+)', lab.plain(out)))
        if len(queried) < 2:
            raise RuntimeError('live capture needs query log lines for distinct servers')
    return kept, traffic, first_response, traffic_end, first_request


def boot(args, tmp, shell, interpreter):
    """One boot of the image: its frames from the display's first picture through
    TRAFFIC (its HTTP/3 steps run by INTERPRETER, aioquic's Python) and recording.FINALE, the
    quiet screen's last picture, the bodies kept and the dashboard's PNG (taken by SHELL, the
    headless Chromium shell, as shoot_dashboard does; not with SHELL None), or None when the
    console has no line for NTP's first adjustment (the move to NTP's time is in the pictures:
    boot again)."""
    out = qemu_run.output_file()
    display = 'VGA,xres=%d,yres=%d' % args.display
    command = lab.boot_command(args.image, 'x86_64', tmp, display)
    forwarded = live_net.ports() if args.live_net else None
    if args.lan_tap:
        pos = command.index('-netdev') + 1
        command[pos] = 'tap,id=n0,ifname=%s,script=no,downscript=no' % args.lan_tap
    elif forwarded:
        command[command.index('-netdev') + 1] = live_net.netdev(forwarded)
    boot_started = time.monotonic()
    held = contextlib.ExitStack()  # the dashboard held open through the traffic
    guest = subprocess.Popen(command, stdout=out,
                             stderr=subprocess.STDOUT)
    recorder = Recorder(lambda path: lab.monitor(tmp, 'screendump ' + path), tmp,
                        pacing(args, 'boot'))
    try:
        # From the grid's first picture (the firmware's screen before it is not the log);
        # the line kept for the site's reader (DISPLAY_LINE).
        shown = wait_for(out, DISPLAY_SHOWN, 30)
        recorder.start()
        # hello.cpp passes web::mdns: the ready line names vtr.local, which may come before
        # the lease (DHCP's first message waits a random delay).
        addr = wait_for(out, r' dhcp address ([0-9.]+),', 60).group(1)
        host, plain, tls, udp = live_net.reach(addr, forwarded)
        # NTP set the clock: the log's lines show UTC from then on.
        wait_for(out, r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} ', 120 if live(args) else 60)
        # NTP's first adjustment after the RTC's time (host_events::ntp_adjusted; mirrored in
        # hello_qemu_test.py's MOVED_LINE).
        if not re.search(r" I ntp  clock moved from the RTC's time to NTP's by ",
                         lab.plain(out)):
            recorder.stop()
            return None
        print('screenshots: %s ready, its clock on NTP\'s time; driving the traffic' % addr)
        seen = self_signed_check.identity(lab.output(out))
        if seen is None:
            raise RuntimeError('no certificate printed on the console')
        secure = Http2(host, seen[0], self_signed_check.fingerprint_of, tls)
        quic = Http3(host, seen[1], interpreter, port=udp)
        # The dashboard is open through the traffic, let go before the settling: its live
        # stream and its polling would change every settling frame (MAX_GIF_BYTES).
        if shell is not None:
            held.enter_context(held_dashboard(
                shell, args.dashboard_width, os.path.join(tmp, 'held-profile'),
                'http://%s:%d/' % (host, plain), args.dashboard_wait))
        kept, traffic, first_response, traffic_end, first_request = drive_before_ensemble(
            out, args, host, secure, quic, plain, recorder, held.close)
        secure.close()  # its line in the Network zone ends before the last picture's begin
        timing = {'boot_to_first_request_s': first_request - boot_started,
                  'boot_to_first_response_s': first_response - boot_started,
                  'boot_to_ensemble_ready_s':
                      time.monotonic() - boot_started if live(args) else None}
        print('screenshots: timeline %s' % json.dumps(timing), flush=True)
        ppm = os.path.join(tmp, 'screen.ppm')
        ended = None

        def last_picture():
            nonlocal ended
            if recorder.is_alive():
                recorder.stop()
            ended = time.monotonic()
            lab.monitor(tmp, 'screendump ' + ppm)

        known = (seen[0], self_signed_check.fingerprint_of, tls)
        finale = time.monotonic()
        recorder.pace(pacing(args, 'traffic'))
        with recording.finale(drive, Http1(host, plain), Https1(host, *known),
                              Http2(host, *known), quic,
                              lambda: time.sleep(recording.FINALE_PAUSE_S)):
            if qemu_run.screendump_when_quiet(lambda: lab.output(out), last_picture) is None:
                raise RuntimeError('the console never went quiet for a screendump')
        # The display is taken: the browser's own requests may scroll the log from here.
        if shell is not None:
            with cdp.Browser(shell, args.dashboard_width, 600,
                             os.path.join(tmp, 'profile')) as page:
                kept['dashboard'] = shoot_dashboard(
                    page, 'http://%s:%d/' % (host, plain), args.dashboard_width,
                    args.dashboard_wait, Http1(host, plain).request)
        if live(args):
            conn = http.client.HTTPConnection(host, plain, timeout=20)
            try:
                conn.request('GET', '/ntp', headers={'Accept': 'application/json'})
                response = conn.getresponse()
                if response.status != 200:
                    raise RuntimeError('live NTP status returned %d' % response.status)
                kept['ntp'] = json.loads(response.read())
            finally:
                conn.close()
            if sum(s.get('accepted', 0) > 0 for s in kept['ntp']['sources']) < 2:
                raise RuntimeError('live capture needs replies from multiple NTP sources')
            if sum(s['state'] in ('selected', 'combined')
                   for s in kept['ntp']['sources']) < 2:
                raise RuntimeError('live capture needs multiple contributing NTP sources')
            if args.live_net or args.live_ntp:
                live_net.check_sources(kept['ntp'], args.resolved)
            recording.check_addresses([lab.plain(out), json.dumps(kept['ntp'])],
                                      recording.host_addresses())
        return {'kept': kept, 'frames': recorder.frames, 'end': ended, 'last': ppm,
                'traffic': traffic, 'traffic_end': traffic_end, 'finale': finale,
                'timing': timing, 'display': shown.group(1)}
    except (RuntimeError, OSError) as e:
        log = os.path.join(tmp, 'console.log')
        with open(log, 'w') as f:
            f.write(lab.output(out))
        if 'host' in locals():
            try:
                conn = http.client.HTTPConnection(host, plain, timeout=3)
                conn.request('GET', '/ntp', headers={'Accept': 'application/json'})
                response = conn.getresponse()
                with open(os.path.join(tmp, 'ntp-failed.json'), 'w') as f:
                    f.write(response.read().decode('utf-8', 'replace'))
                conn.close()
            except OSError:
                pass
        raise RuntimeError('%s (the console: %s)' % (e, log)) from e
    finally:
        held.close()
        recorder.done.set()
        guest.kill()
        guest.wait()


def firmware_frames(pictures):
    """How many leading pictures still show the firmware's screen: the console prints the
    display line before the screen is redrawn, so the first screendump can catch the boot
    logo. The grid draws from a palette of a handful of colors (GRID_MAX_COLORS); the
    logo's picture has many more. The zoned display (web::zoned_display) blends its shapes
    in more colors too, but its status bar's color fills the top-left pixel, which the
    firmware's black screen does not have. Never the last picture."""
    skip = 0
    corner = pictures[-1][2][:3]
    while skip + 1 < len(pictures):
        rgb = pictures[skip][2]
        if len({rgb[i:i + 3] for i in range(0, len(rgb), 3)}) <= GRID_MAX_COLORS:
            break
        if rgb[:3] == corner:
            break
        skip += 1
    return skip


def write_animation(run, path, log=print):
    """The GIF of a boot's frames and its last picture: its size in bytes. Refuses one
    over MAX_GIF_BYTES (a longer --interval takes fewer frames)."""
    pictures = [png.read_ppm(p) for _, p in run['frames']] + [png.read_ppm(run['last'])]
    times = [t for t, _ in run['frames']]
    skip = firmware_frames(pictures)
    pictures, times = pictures[skip:], times[skip:]
    speeds = frame_speeds(times, run['traffic'], run.get('traffic_end'), run.get('finale'))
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


def http3_interpreter(traffic, find=lambda: h3_fetch.python()):
    """The aioquic Python that runs TRAFFIC's HTTP/3 steps (find(): h3_fetch.python), or
    None when it has none; a RuntimeError when it has some and none is found."""
    if not any(kind == 'h3' for kind, _ in traffic):
        return None
    interpreter = find()
    if interpreter is None:
        raise RuntimeError('no aioquic Python for the HTTP/3 traffic (VTR_AIOQUIC_PYTHON, or '
                           '~/.local/opt/aioquic-*/bin/python, as hello_qemu_test.py finds it)')
    return interpreter


# In fixture mode, time.home.arpa's address: a second address of the lab's tap, where the
# same chronyd answers as at pool.ntp.org's (HOST_ADDR), so the guest has a local NTP server
# as the live modes do, and its lookup is not a DNS failure on the log. Outside dnsmasq's
# DHCP range (netns.Dnsmasq's).
LOCAL_NTP_ADDR = '192.168.100.3'


def fixture_dns_records():
    """dnsmasq's records for fixture mode's NTP names (hello.cpp's web::ntp names,
    live_net.POOL and LOCAL): the pool at the lab's host and the local server at
    LOCAL_NTP_ADDR."""
    return ['--host-record=%s,%s' % (live_net.POOL, lab.HOST_ADDR),
            '--host-record=%s,%s' % (live_net.LOCAL, LOCAL_NTP_ADDR)]


def shots_of(args):
    """The entries of SHOTS that a run with ARGS takes."""
    return [shot for shot in SHOTS
            if not args.recording or shot[1] in ('animation', 'display')]


def take(args, optimizer):
    """Boots the image in the lab, or on the network ARGS name (--lan-tap, --live-net),
    again while the console lacks NTP's first adjustment (up to ATTEMPTS times, once in a
    live mode), drives TRAFFIC and writes the pictures, or with --recording the event log's
    alone: {file: bytes}."""
    make, shell = (None, None) if args.recording else (browser(), headless_shell())
    if shell is None and not args.recording:
        raise RuntimeError('no headless Chromium shell (the dashboard is driven over its '
                           'DevTools pipe): `npx playwright install chromium`')
    interpreter = http3_interpreter(TRAFFIC + DASHBOARD_TRAFFIC)
    peers = json.loads(os.environ.get(live_ntp.ENV, '[]'))
    peer = dns = transport = None
    # The lab's namespace, tap, delay, dnsmasq and chronyd: not on a real network.
    in_lab = not (args.lan_tap or args.live_net)
    if in_lab:
        lab.netns.reexec_in_netns(mount=True)
        lab.netns.setup_tap('tap0', lab.HOST_ADDR + '/24')
        delay_link(lab.netns.sh)
        if not peers:
            lab.netns.sh('ip', 'addr', 'add', LOCAL_NTP_ADDR + '/24', 'dev', 'tap0')
    extra = [
        # --filter-AAAA answers the image's AAAA query (asked first) with no data: dnsmasq
        # 2.91 otherwise refuses it, with no upstream, and the log shows a server failure.
        '--no-resolv', '--no-hosts',
        '--dhcp-option=option:dns-server,' + lab.HOST_ADDR, '--filter-AAAA']
    try:
        if peers:
            transport = live_ntp.Transport(peers)
            extra += live_ntp.dns_records(peers)
        elif in_lab:
            lab.ntp_peer.own_run_chrony()
            peer = lab.ntp_peer.Chronyd(lab.HOST_ADDR, '192.168.100.0/24',
                                        also=(LOCAL_NTP_ADDR,))
            extra += fixture_dns_records()
        if in_lab:
            dns = lab.netns.Dnsmasq('tap0', dns_port=53, extra=extra)
        attempts = 1 if live(args) else ATTEMPTS
        for attempt in range(attempts):
            tmp = tempfile.mkdtemp(prefix='vtr-shots-')
            run = boot(args, tmp, shell, interpreter)
            if run:
                break
            if attempt + 1 < attempts:
                print('screenshots: no line for NTP\'s first adjustment: booting again')
        else:
            raise RuntimeError('no line for NTP\'s first adjustment in each of %d boots'
                               % attempts)
    finally:
        if dns:
            dns.stop()
        if peer:
            peer.stop()
        if transport:
            transport.close()
            print('screenshots: NTP transport %s' % json.dumps(transport.report()), flush=True)
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'capture-timing.json'), 'w') as f:
        json.dump(run['timing'], f, indent=2)
        f.write('\n')
    with open(os.path.join(args.out, DISPLAY_LINE), 'w') as f:
        f.write(run['display'] + '\n')
    if live(args):
        captured = datetime.datetime.now(datetime.timezone.utc).isoformat()
        if args.live_net:
            audit = live_net.audit(args.resolved, run['kept']['ntp'], captured)
        else:
            audit = {'mode': 'lan-tap' if args.lan_tap else 'live-ntp-relay',
                     'captured_utc': captured,
                     'transport': transport.report() if transport else [],
                     'ntp': run['kept']['ntp']}
        with open(os.path.join(args.out, 'ntp-capture.json'), 'w') as f:
            json.dump(audit, f, indent=2)
            f.write('\n')
    sizes = {}
    for name, source, _ in shots_of(args):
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
        sizes[name] = save(picture, target, optimizer, fast=args.quick_png)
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
    if args.live_net:  # before the build and the lock, and again in the run under it
        try:
            args.resolved = live_net.resolve()
        except RuntimeError as e:
            sys.exit('screenshots: %s' % e)
    if not args.no_build and os.environ.get('VTR_IN_NETNS') != '1':
        subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'build',
                        '-p', PRESET, 'hello_web'], check=True)
    note = build_note()  # before the namespace: git there sees another owner
    os.environ.setdefault('VTR_SHOTS_BUILD', note)
    if LOAD_ENV not in os.environ:
        if not args.unlocked:
            sys.exit(locked_run(argv, args))
        os.environ[LOAD_ENV] = start_note(False, perf_lock.load())
    if args.live_ntp and live_ntp.ENV not in os.environ:
        sys.exit(live_ntp.launch([__file__] + list(argv) + ['--no-build']))
    if args.live_ntp:  # the relayed peers, as the host resolved them (live_ntp.launch)
        args.resolved = live_ntp.by_name(json.loads(os.environ[live_ntp.ENV]))
    try:
        sizes = take(args, optimizer)
    except RuntimeError as e:
        sys.exit('screenshots FAILED: %s' % e)
    day = datetime.date.today().isoformat()
    load = '%s and %.2f at the end' % (os.environ[LOAD_ENV], perf_lock.load())
    mode = ('live-net' if args.live_net else 'lan-tap' if args.lan_tap else
            'live-ntp' if args.live_ntp else 'fixture')
    text = captions(shots_of(args), os.environ['VTR_SHOTS_BUILD'], args.display,
                    None if args.recording else args.page_width, day,
                    sizes, load, mode)
    text += ('\nCapture timing: [capture-timing.json](capture-timing.json) records '
             'real boot-to-first-request and response seconds; ensemble readiness '
             'is null outside live modes. These are separate from GIF playback times.\n')
    if live(args):
        text += live_net.capture_note(mode)
    if args.recording:
        with open(os.path.join(OUT, 'README.md')) as f:
            text = recording.keep_others(text, f.read(),
                                         [name for name, _, _ in SHOTS if name not in sizes])
    with open(os.path.join(args.out, 'README.md'), 'w') as f:
        f.write(text)
    print('screenshots: wrote %s' % ', '.join(os.path.join(args.out, n) for n in sizes))


if __name__ == '__main__':
    main()
