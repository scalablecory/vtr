#!/usr/bin/env python3
"""hello-web's UEFI image on QEMU in an unprivileged network namespace (ctest
hello_web_qemu): dnsmasq on tap0 leases the address and names itself the DNS server, and
answers pool.ntp.org with the host's address, where chronyd serves its local clock
(ntp_peer.py: a real NTP peer for web::ntp). In order:

1. boot: the serial console's ready line, its time since power-on recorded (the boot
   time); GET / is the greeting, GET /items/1 an item, GET /items/9 404; GET /fail and
   /fail/plain are 500 (hello_web: the error page, the trace of the throw as addresses;
   the HTTPS and mDNS images: bare),
   and the image serves the next request on that connection and on a new one;
2. GET /now: 503 with Retry-After until the image's NTP clock is set from chronyd, then
   200 with the time within 2 s of the host's, and a Date field; GET /ntp shows the source
   and at most one step (the clock started at the firmware's RTC);
3. chronyd and dnsmasq stopped: GET /now is still the time (the clock's holdover).

With --https (hello_web_https_qemu: the image that asks for HTTPS without credentials, and
for HTTP/2), step 1 first checks the certificate the image made (self_signed_check.py): the
one whose fingerprint the console printed last, naming the leased address; GETs /,
/items/1 and /items/9 through curl pinning the printed key, over HTTP/1.1 and over HTTP/2;
and /cert. Then it GETs the same over HTTPS on 443 (TLS 1.3, verified against that
certificate alone), the same answers from the same table, and step 2 /now over HTTPS too.

With --mdns NAME (hello_web_mdns_qemu: the image that asks for mDNS), step 1 waits for the
mDNS ready line instead ("ready: NAME.local serving HTTP at ..."), and finds the address by
resolving NAME.local with an mDNS query (cross-checked with dig to port 5353), not from the
console.

With --display DEVICE (hello_web_qemu: hello.cpp passes web::event_log), QEMU has that
display device (q35's `VGA,xres=W,yres=H`, AArch64's `ramfb`), and at the end, with the
console quiet: the event log's lines are on the console (the lease, each request, the
NTP pool's lookup, the source added and the clock seeded from the RTC; a step, if any,
under 3 s), and QEMU's screendump (through its monitor) is the text grid
those coloured console lines draw (tools/test-runner/screen_text.py's console replay),
pixel for pixel, its status line read back and matched to STATUS_LINE (the clock's offset
under a second shown, not "ntp not synchronized"). --save-screen PNG
(or $VTR_SAVE_SCREEN_DIR) keeps the screendump, and a copy zoomed twice beside it.

usage: hello_qemu_test.py IMAGE [--arch x86_64|aarch64] [--https] [--mdns NAME]
                          [--display DEVICE] [--save-screen PNG]
"""
import http.client
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
import ntp_peer  # noqa: E402
import qemu_run  # noqa: E402
import self_signed_check  # noqa: E402

HOST_ADDR = '192.168.100.1'
READY = re.compile(r'ready: serving HTTP on http://([0-9.]+)/ at (\d+) ms since power-on')
MDNS_READY = r'ready: %s\.local serving HTTP at (\d+) ms since power-on'
# The display's status line: web_host::format_status
# (platforms/web-host/common/include/vtr/web_host/event_log.hpp): change both.
#   The run reads it at the end, after the clock was set: the stratum at the last
#   adjustment (none just after a step), the clock's offset after it, bounded under a
#   second (chronyd on the host is the only source, so it is near zero: a step's size here
#   is the bug of showing the adjustment, not the offset), and its age.
STATUS_LINE = re.compile(
    r'vtr  192\.168\.100\.\d+  up \d+:[0-5]\d:[0-5]\d  requests (\d+)  '
    r'ntp(?: stratum \d+)?  offset -?(?:\d{1,3} ns|\d{1,3}\.\d{3} (?:us|ms))  '
    r'synced \d+ s ago$')
# The event log's lines the run must have put on the console (SGR codes removed).
LOG_LINES = [
    r' I dhcp address 192\.168\.100\.\d+, DNS server 192\.168\.100\.1$',
    r' I http GET / HTTP/1\.1 200 ',
    r' N http GET /items/9 HTTP/1\.1 404 ',
    r' E http GET /fail HTTP/1\.1 threw: 500 ',
    r' I dns  pool\.ntp\.org → 192\.168\.100\.1$',
    r' I ntp  192\.168\.100\.1 added from the pool$',
    r' I ntp  clock seeded from the RTC: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$',
    r' W http GET /now HTTP/1\.1 503 ',
    r' I http GET /now HTTP/1\.1 200 ',
    r' I http GET /ntp HTTP/1\.1 200 ',
]
# The clock starts at the firmware's RTC (UTC, QEMU's default), which counts whole seconds:
# NTP's first adjustment is that truncation, a step under 3 s, or a slew when it is under
# the step threshold (128 ms; the slew's line is debug, below the log's level).
SMALL_STEP = re.compile(r' I ntp  clock stepped by -?(?:\d{1,3} ns|\d{1,3}\.\d{3} (?:us|ms)|'
                        r'[0-2]\.\d{3} s)$')


def get(addr, path, tls=None, fields=()):
    """(status, body) of GET path, over HTTPS when `tls` is an ssl context, or (None,
    error); with `fields`, (status, body, {field: value or None})."""
    got = _get(addr, path, tls)
    if not fields:
        return got[:2]
    return got[0], got[1], {f: (got[2].getheader(f) if got[2] else None) for f in fields}


def _get(addr, path, tls):
    """(status, body, response) of GET path, or (None, error, None)."""
    if tls is None:
        c = http.client.HTTPConnection(addr, 80, timeout=20)
    else:
        c = http.client.HTTPSConnection(addr, 443, timeout=20, context=tls)
    try:
        if tls is not None:
            # The self-signed certificate names the leased address: verified as that.
            raw = socket.create_connection((addr, 443), timeout=20)
            c.sock = tls.wrap_socket(raw, server_hostname=addr)
        c.request('GET', path, headers={'Host': 'vtr.local'})
        r = c.getresponse()
        return r.status, r.read().decode('utf-8', 'replace'), r
    except (OSError, http.client.HTTPException) as e:
        return None, str(e), None
    finally:
        c.close()


def check_time(addr, tls):
    """GET /now until the image's NTP clock is set (503 with Retry-After until then), then
    the time with Date, and /ntp: why it is wrong, or None."""
    name = 'https' if tls else 'http'
    deadline = time.monotonic() + 30
    while True:
        status, body, fields = get(addr, '/now', tls, ('Retry-After', 'Date'))
        if status == 200:
            break
        retry = fields['Retry-After']
        if status != 503 or retry is None or int(retry) < 1 or fields['Date'] is not None:
            return 'GET /now (%s): %r %r, wanted 503 with Retry-After, no Date' % (
                name, (status, body), fields)
        if time.monotonic() > deadline:
            return 'GET /now (%s): still 503 after 30 s' % name
        time.sleep(0.5)
    late = ntp_peer.time_problem(body)
    if late:
        return late
    if fields['Date'] is None:
        return 'GET /now (%s): no Date with the clock set' % name
    status, page = get(addr, '/ntp', tls)
    # The clock seeded from the RTC: one small step, or none (a slew set it).
    if (status != 200 or not re.search(r'  steps [01]  ', page) or
            '\n%s:123 ' % HOST_ADDR not in page):
        return 'GET /ntp (%s): %r' % (name, (status, page))
    print('hello_qemu: GET /now 200 %s (%s); /ntp shows the source %s, %s' %
          (body.strip(), name, HOST_ADDR, re.search(r'steps \d+', page).group(0)))
    return None


# What hello_web's error page holds for each failing route: /fail raises a vtr::failure,
# /fail/plain throws the application's own exception; both have the trace of their throw.
PAGE_PARTS = {
    '/fail': ('<title>500 Internal Server Error</title>', 'exception: vtr::state_conflict\n',
              'what: closed\n', 'trace (the throw first):\n  #0 0x'),
    # The image names a type by its mangled name (no_symbols: no demangler), so `4oops`.
    '/fail/plain': ('<title>500 Internal Server Error</title>',
                    'what: &lt;oops&gt; &amp; &quot;why&quot;\n',
                    'trace (the throw first):\n  #0 0x'),
}


def check_fail(addr, error_page):
    """For /fail and /fail/plain: GET it then GET /items/0 on one connection, then GET / on
    a new one: why it is wrong, or None. hello_web passes web::error_page: each is the page
    (PAGE_PARTS), its trace as addresses (an image has no symbol table); the HTTPS and mDNS
    images do not: a bare 500."""
    for path, parts in PAGE_PARTS.items():
        c = http.client.HTTPConnection(addr, 80, timeout=20)
        try:
            c.request('GET', path, headers={'Host': 'vtr.local'})
            r = c.getresponse()
            status, body = r.status, r.read().decode('utf-8', 'replace')
            c.request('GET', '/items/0', headers={'Host': 'vtr.local'})
            r = c.getresponse()
            after = r.status, r.read().decode('utf-8', 'replace')
        except (OSError, http.client.HTTPException) as e:
            return 'GET %s, then /items/0 on its connection: %s' % (path, e)
        finally:
            c.close()
        if status != 500:
            return 'GET %s: %r, wanted 500' % (path, status)
        if error_page:
            for part in parts:
                if part not in body:
                    return 'GET %s: the page lacks %r:\n%s' % (path, part, body)
        elif body:
            return 'GET %s: a body %r without the error page' % (path, body[:200])
        if after != (200, 'boot'):
            return 'GET /items/0 after %s on its connection: %r' % (path, after)
        if get(addr, '/')[0] != 200:
            return 'GET / on a new connection after %s: not 200' % path
        print('hello_qemu: GET %s 500 (%s), then served on the same and a new connection' %
              (path, 'the page' if error_page else 'bare'))
    return None


def output(out):
    out.seek(0)
    return out.read()


def boot_command(image, arch, tmp, display=None):
    vars_ = os.path.join(tmp, 'vars.fd')
    shutil.copy(qemu_run.vars_template(arch), vars_)
    img = os.path.join(tmp, 'esp.img')
    shutil.copy(image, img)
    cmd = qemu_run.qemu_command(
        img, vars_, netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
        mac='02:76:74:72:00:03', arch=arch, cpu='host' if arch == 'x86_64' else 'max',
        devices=(display,) if display else ())
    if display:
        cmd += ['-monitor', 'unix:%s,server=on,wait=off' % os.path.join(tmp, 'monitor')]
    return cmd


def monitor(tmp, command):
    """Runs COMMAND on QEMU's monitor (its socket in TMP), waiting for the next prompt."""
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(20)
        s.connect(os.path.join(tmp, 'monitor'))
        seen = b''
        while b'(qemu) ' not in seen:
            seen += s.recv(4096)
        s.sendall(command.encode() + b'\n')
        seen = b''
        while b'(qemu) ' not in seen:
            seen += s.recv(4096)


def save_screen(ppm, target):
    """Keeps the screendump at TARGET as a PNG, and zoomed twice beside it (-x2.png)."""
    st = qemu_run.screen_text_module()
    w, h, rgb = st.read_ppm(ppm)
    st.write_png(target, w, h, rgb)
    zoomed = os.path.splitext(target)[0] + '-x2.png'
    st.write_png(zoomed, w, h, rgb, 2)
    print('hello_qemu: screendump saved as %s and %s' % (target, zoomed))


def check_screen(out, tmp, image, display, save):
    """With the console quiet, the log's lines are on it and the screendump is their grid:
    why not, or None."""
    st = qemu_run.screen_text_module()
    ppm = os.path.join(tmp, 'screen.ppm')
    for _ in range(5):
        # Past the drain's last line and a status refresh: the paint task reads the status
        # line once per text_grid::status_period (1 s, log_sink.hpp), so a step just before
        # the quiet shows only at the next refresh.
        time.sleep(1.2)
        before = output(out)
        monitor(tmp, 'screendump ' + ppm)
        if output(out) == before:
            break
    else:
        return 'the console never went quiet for a screendump'
    plain = st.SGR.sub('', before)
    for want in LOG_LINES:
        if not re.search(want, plain, re.MULTILINE):
            return 'no log line matching %r on the console' % want
    steps = re.findall(r' I ntp  clock stepped by .*$', plain, re.MULTILINE)
    for line in steps:
        if not SMALL_STEP.search(line):
            return 'a step that is not the RTC\'s error: %r' % line
    print('hello_qemu: the event log on the console has the %d lines wanted' % len(LOG_LINES))
    targets = [save] if save else []
    if os.environ.get('VTR_SAVE_SCREEN_DIR'):
        name = '%s_%s.png' % (os.path.splitext(os.path.basename(image))[0],
                              re.sub(r'[^A-Za-z0-9_.=-]+', '_', display))
        targets.append(os.path.join(os.environ['VTR_SAVE_SCREEN_DIR'], name))
    for target in targets:
        save_screen(ppm, target)
    if not st.check(before, ppm, out=lambda s: print('hello_qemu: ' + s), console=True,
                    status=STATUS_LINE):
        return 'the screendump is not the event log the console shows'
    return None


def check_self_signed(addr, out, tmp, checks):
    """The certificate the image made (self_signed_check.py): the one whose fingerprint the
    console printed last (reissued for the lease), naming ADDR, and CHECKS through curl over
    HTTP/1.1 and HTTP/2 pinning the printed key, and /cert. The ssl context trusting it, or
    a RuntimeError."""
    deadline = time.monotonic() + 10
    while True:
        seen = self_signed_check.identity(output(out))
        trusted = None
        if seen:
            trusted = self_signed_check.trust(addr, 443, seen[0], tmp)
            if not isinstance(trusted, str):
                break
        if time.monotonic() > deadline:
            raise RuntimeError(trusted or 'no certificate lines on the console')
        time.sleep(0.5)  # the reissue for the lease may not have been printed yet
    fingerprint, pin = seen
    pem, tls = trusted
    print('hello_qemu: the served certificate is the one printed, %s' % fingerprint)
    problem = self_signed_check.check_curl(addr, 443, checks, pem, pin,
                                           lambda s: print('hello_qemu: ' + s))
    if problem is None:
        problem = self_signed_check.check_cert_route(fingerprint, pin,
                                                     lambda path: get(addr, path, tls))
    if problem:
        raise RuntimeError(problem)
    return tls


def main():
    image = sys.argv[1]
    arch = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv else 'x86_64'
    tls = None
    secure = '--https' in sys.argv
    mdns = sys.argv[sys.argv.index('--mdns') + 1] if '--mdns' in sys.argv else None
    display = sys.argv[sys.argv.index('--display') + 1] if '--display' in sys.argv else None
    save = sys.argv[sys.argv.index('--save-screen') + 1] if '--save-screen' in sys.argv else None
    ready_line = re.compile(MDNS_READY % re.escape(mdns)) if mdns else READY
    if not ntp_peer.available():
        print('SKIP: chronyd not installed')
        sys.exit(77)
    netns.reexec_in_netns(mount=True)
    netns.setup_tap('tap0', HOST_ADDR + '/24')
    ntp_peer.own_run_chrony()
    peer = ntp_peer.Chronyd(HOST_ADDR, '192.168.100.0/24')
    # DHCP as the other tests have it, and DNS on the same address: pool.ntp.org is the
    # host, and nothing is forwarded.
    dns = netns.Dnsmasq('tap0', dns_port=53, extra=[
        '--no-resolv', '--no-hosts', '--address=/pool.ntp.org/' + HOST_ADDR,
        '--dhcp-option=option:dns-server,' + HOST_ADDR, '--log-queries'])
    tmp = tempfile.mkdtemp(prefix='vtr-hello-')
    out = qemu_run.output_file()
    guest = subprocess.Popen(boot_command(image, arch, tmp, display), stdout=out,
                             stderr=subprocess.STDOUT)
    started = time.monotonic()
    problem = None
    try:
        deadline = started + (60 if arch == 'x86_64' else 180)
        ready = None
        while time.monotonic() < deadline and guest.poll() is None:
            ready = ready_line.search(output(out))
            if ready:
                break
            time.sleep(0.2)
        if not ready:
            raise RuntimeError('no ready line on the console')
        if mdns:
            # Found by name: a multicast query, confirmed by dig sent to the responder.
            boot_ms = int(ready.group(1))
            addr = netns.resolve(mdns, time.time() + 20)
            if not addr.startswith('192.168.100.'):
                raise RuntimeError('%s.local resolved to %s, not the lease' % (mdns, addr))
            print('hello_qemu: %s.local resolves to %s' % (mdns, addr))
        else:
            addr, boot_ms = ready.group(1), int(ready.group(2))
        print('hello_qemu: ready at %s, %d ms since power-on (%.1f s after QEMU started)' %
              (addr, boot_ms, time.monotonic() - started))
        checks = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, 'serve'),
                  ('/items/9', 404, None)]
        if secure:
            tls = check_self_signed(addr, out, tmp, checks)
        schemes = [None] if tls is None else [None, tls]
        for scheme in schemes:
            name = 'https' if scheme else 'http'
            for path, status, body in checks:
                got = get(addr, path, scheme)
                if got[0] != status or (body is not None and got[1] != body):
                    raise RuntimeError('GET %s (%s): %r, wanted %r %r' %
                                       (path, name, got, status, body))
                print('hello_qemu: GET %s %d (%s)' % (path, status, name))
        fail_problem = check_fail(addr, tls is None and mdns is None)
        if fail_problem:
            raise RuntimeError(fail_problem)
        synced = time.monotonic()
        for scheme in schemes:
            time_problem = check_time(addr, scheme)
            if time_problem:
                raise RuntimeError(time_problem)
        print('hello_qemu: the clock set %.1f s after the routes' % (time.monotonic() - synced))
        peer.stop()
        dns.stop()
        got = get(addr, '/now')
        late = ntp_peer.time_problem(got[1]) if got[0] == 200 else 'GET /now: %r' % (got,)
        if late:
            raise RuntimeError('with the NTP server and DNS gone: ' + late)
        print('hello_qemu: GET /now 200 with the NTP server and DNS gone (holdover)')
        if display:
            screen_problem = check_screen(out, tmp, image, display, save)
            if screen_problem:
                raise RuntimeError(screen_problem)
    except RuntimeError as e:
        problem = str(e)
    finally:
        guest.kill()
        guest.wait()
        dns.stop()
        peer.stop()
    if problem:
        sys.stdout.write(output(out)[-4000:])
        sys.stdout.write(dns.read_log()[-2000:])
        sys.exit('hello_qemu FAILED: ' + problem)
    print('hello_qemu ok: %s, %.1f s' % (arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
