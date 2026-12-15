#!/usr/bin/env python3
"""Takes the README's screenshots of hello-web from the booted image, not drawn: the
event log on the QEMU display, and the error page for GET /fail and /fail/plain as a
headless browser shows it. Writes them, optimized, under examples/hello-web/docs/ with
docs/README.md captioning each with what it shows and the build it came from.

usage: tools/screenshots/screenshots.py [--image IMG] [--no-build] [--out DIR]
                                        [--display WxH] [--page-width PX]

To retake them (after a change to what they show: the event log's lines or colours, the
status line, the error page, the routes): run it with no arguments, look at the PNGs, and
commit them with docs/README.md. It builds hello_web on kvm-x86_64 (--image IMG and
--no-build use an image already built), then in an unprivileged network namespace (the
lab of examples/hello-web/tests/hello_qemu_test.py: dnsmasq's lease and DNS, chronyd as
pool.ntp.org) boots it under QEMU with `VGA,xres=W,yres=H` (--display, 800x480 by
default: the text grid's scale 1, 100 columns for the status line and 29 rows of log, so
the log fills the picture), waits for NTP to set the
clock, and drives TRAFFIC: HTTP/1.1 on port 80 and HTTP/2 on port 443 alternating, the
HTTP/2 requests on one connection (one handshake line, then its requests), JSON GETs and
POSTs, a 404, a 400 and the two failing routes. Then, the console quiet, QMP's
screendump of the display; and each failing route's page (fetched as text/html during the
traffic) rendered by headless Chromium (Playwright's, in ~/.cache/ms-playwright) or else
`firefox --headless` at --page-width pixels, cropped to its content.

Every PNG is written indexed when it has at most 256 colours, then optimized losslessly by
the first of oxipng, zopflipng and optipng found (tools/README.md says how to get oxipng);
with none the run refuses before booting. Needs chronyd, dnsmasq, KVM and QEMU (as
hello_web_qemu does). Its tests: tools/tests/test_screenshots.py (the PNG work, the
HTTP/2 client, the traffic driver and the captions, on fixtures; no QEMU run).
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
import time
import http.client
import json

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import h2  # noqa: E402
import png  # noqa: E402

PRESET = 'kvm-x86_64'
IMAGE = os.path.join(ROOT, 'build', PRESET, 'vtr', 'hello-web', 'hello_web.img')
OUT = os.path.join(ROOT, 'examples', 'hello-web', 'docs')
HOST = 'vtr.local'
# Seconds between the traffic's steps, so that each line has its own time on the screen.
STEP_PAUSE_S = 0.15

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
    ('h2', [('GET', '/', None, 200, None), ('GET', '/now', None, 200, None)]),
    ('h1', ('GET', '/fail/plain', None, 500, 'fail-plain.html')),
    ('h2', [('GET', '/items/0', None, 200, None)]),
    ('h1', ('GET', '/now', None, 200, None)),
]

# The pictures: file, the page it is rendered from (None: the display), caption.
SHOTS = [
    ('event-log.png', None,
     'The event log on the QEMU display: the status line (address, UTC, requests, NTP '
     'stratum and offset), the lease, DNS and NTP at boot, the clock stepped, then HTTP/1.1 '
     'requests interleaved with HTTP/2 ones on one TLS connection (one handshake, then its '
     'requests), JSON GETs and POSTs, a 404, a 400, and the two failing routes in red.'),
    ('error-page-fail.png', 'fail.html',
     'GET /fail with web::error_page{}: the vtr::failure kind, its code and what(), and the '
     'stack trace of the raise.'),
    ('error-page-fail-plain.png', 'fail-plain.html',
     'GET /fail/plain: an exception of the application\'s own type, its what() with <, & '
     'and " escaped, and the trace of its throw.'),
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
    ap.add_argument('--page-width', type=int, default=760,
                    help='the browser\'s width for the error page, in pixels')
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


def captions(shots, build, display, page_width, day, sizes):
    """docs/README.md: each picture named and captioned, with the build and run it came
    from. SIZES: {file: bytes}."""
    lines = ['# hello-web screenshots', '',
             'Taken by `tools/screenshots/screenshots.py` (rerun it to retake them) on %s, '
             'from hello_web on %s built at %s: the display at %dx%d under QEMU, the error '
             'pages in a headless browser %d pixels wide. Generated: do not edit by hand.'
             % (day, PRESET, build, display[0], display[1], page_width), '']
    for name, _, caption in shots:
        lines += ['- `%s` (%d bytes): %s' % (name, sizes[name], caption)]
    return '\n'.join(lines) + '\n'


def browser():
    """The headless browser's command maker: f(html, png, width, height) -> argv; or None."""
    shells = sorted(glob.glob(os.path.expanduser(
        '~/.cache/ms-playwright/chromium_headless_shell-*/*/chrome-headless-shell')))
    if shells:
        return lambda html, out, w, h: [
            shells[-1], '--no-sandbox', '--hide-scrollbars', '--force-device-scale-factor=1',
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


def save(picture, path, optimizer, log=print):
    """Writes the picture (indexed when it can be) and optimizes it: its size in bytes."""
    kind = png.write_png(path, *picture)
    before, after = png.optimize(path, optimizer)
    log('screenshots: %s %dx%d, %s, %s: %d -> %d bytes' % (
        os.path.basename(path), picture[0], picture[1], 'indexed' if kind == 3 else 'RGB',
        optimizer[0], before, after))
    return after


def console_text(out):
    out.seek(0)
    return out.read()


def wait_for(out, pattern, timeout, plain):
    """Waits until the console (SGR codes removed by PLAIN) matches PATTERN: the match."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = re.search(pattern, plain(console_text(out)), re.MULTILINE)
        if found:
            return found
        time.sleep(0.2)
    raise RuntimeError('no console line matching %r in %d s' % (pattern, timeout))


def take(args, optimizer):
    """Boots the image in the lab, drives TRAFFIC and writes the pictures."""
    sys.path.insert(0, os.path.join(ROOT, 'examples', 'hello-web', 'tests'))
    import hello_qemu_test as lab  # the lab's helpers, its netns, ntp_peer and qemu_run
    st = lab.qemu_run.screen_text_module()
    plain = lambda text: st.SGR.sub('', text)  # noqa: E731
    make = browser()
    if make is None:
        raise RuntimeError('no headless browser: Playwright\'s Chromium or firefox')
    lab.netns.reexec_in_netns(mount=True)
    lab.netns.setup_tap('tap0', lab.HOST_ADDR + '/24')
    lab.ntp_peer.own_run_chrony()
    peer = lab.ntp_peer.Chronyd(lab.HOST_ADDR, '192.168.100.0/24')
    dns = lab.netns.Dnsmasq('tap0', dns_port=53, extra=[
        # --filter-AAAA answers the image's AAAA query (asked first) with no data: dnsmasq
        # 2.91 otherwise refuses it, with no upstream, and the log shows a server failure.
        '--no-resolv', '--no-hosts', '--host-record=pool.ntp.org,' + lab.HOST_ADDR,
        '--dhcp-option=option:dns-server,' + lab.HOST_ADDR, '--filter-AAAA'])
    tmp = tempfile.mkdtemp(prefix='vtr-shots-')
    out = lab.qemu_run.output_file()
    display = 'VGA,xres=%d,yres=%d' % args.display
    guest = subprocess.Popen(lab.boot_command(args.image, 'x86_64', tmp, display), stdout=out,
                             stderr=subprocess.STDOUT)
    try:
        # hello.cpp passes web::mdns: the ready line names vtr.local, which may come before
        # the lease (DHCP's first message waits a random delay).
        addr = wait_for(out, r' dhcp address (192\.168\.100\.\d+),', 60, plain).group(1)
        # NTP set the clock: the log's lines show UTC from then on.
        wait_for(out, r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} ', 60, plain)
        print('screenshots: %s ready, its clock set; driving the traffic' % addr)
        seen = lab.self_signed_check.identity(console_text(out))
        if seen is None:
            raise RuntimeError('no certificate printed on the console')
        secure = Http2(addr, seen[0], lab.self_signed_check.fingerprint_of)
        kept = drive(TRAFFIC, Http1(addr).request, secure.requests)
        ppm = os.path.join(tmp, 'screen.ppm')
        for _ in range(10):
            time.sleep(1.2)  # past a status line refresh (1 s)
            before = console_text(out)
            lab.monitor(tmp, 'screendump ' + ppm)
            if console_text(out) == before:
                break
        else:
            raise RuntimeError('the console never went quiet for a screendump')
        os.makedirs(args.out, exist_ok=True)
        sizes = {}
        for name, page, _ in SHOTS:
            if page is None:
                picture = png.read_ppm(ppm)
            else:
                html = os.path.join(tmp, page)
                with open(html, 'w') as f:
                    f.write(kept[page])
                picture = render_page(make, html, os.path.join(tmp, name), args.page_width)
            sizes[name] = save(picture, os.path.join(args.out, name), optimizer)
    except (RuntimeError, OSError) as e:
        log = os.path.join(tmp, 'console.log')
        with open(log, 'w') as f:
            f.write(console_text(out))
        raise RuntimeError('%s (the console: %s)' % (e, log)) from e
    finally:
        guest.kill()
        guest.wait()
        dns.stop()
        peer.stop()
    return sizes


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    optimizer = png.find_optimizer()
    if optimizer is None:
        sys.exit('screenshots: no PNG optimizer (oxipng, zopflipng or optipng): '
                 'tools/README.md says how to install oxipng')
    if not args.no_build and os.environ.get('VTR_IN_NETNS') != '1':
        subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'build',
                        '-p', PRESET, 'hello_web'], check=True)
    note = build_note()  # before the namespace: git there sees another owner
    os.environ.setdefault('VTR_SHOTS_BUILD', note)
    try:
        sizes = take(args, optimizer)
    except RuntimeError as e:
        sys.exit('screenshots FAILED: %s' % e)
    day = datetime.date.today().isoformat()
    text = captions(SHOTS, os.environ['VTR_SHOTS_BUILD'], args.display, args.page_width, day,
                    sizes)
    with open(os.path.join(args.out, 'README.md'), 'w') as f:
        f.write(text)
    print('screenshots: wrote %s' % ', '.join(os.path.join(args.out, n) for n in sizes))


if __name__ == '__main__':
    main()
