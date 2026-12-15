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
   200 with the time within 2 s of the host's, and a Date field; GET /ntp shows the step
   and the source;
3. chronyd and dnsmasq stopped: GET /now is still the time (the clock's holdover).

With --https CA (hello_web_https_qemu: the image that asks for HTTPS), step 1 also GETs /,
/items/1 and /items/9 over HTTPS on 443 (TLS 1.3, the chain verified to the root in CA for
vtr.local), the same answers from the same table, and step 2 /now over HTTPS too.

With --mdns NAME (hello_web_mdns_qemu: the image that asks for mDNS), step 1 waits for the
mDNS ready line instead ("ready: NAME.local serving HTTP at ..."), and finds the address by
resolving NAME.local with an mDNS query (cross-checked with dig to port 5353), not from the
console.

usage: hello_qemu_test.py IMAGE [--arch x86_64|aarch64] [--https CA] [--mdns NAME]
"""
import http.client
import os
import re
import shutil
import socket
import ssl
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

HOST_ADDR = '192.168.100.1'
READY = re.compile(r'ready: serving HTTP on http://([0-9.]+)/ at (\d+) ms since power-on')
MDNS_READY = r'ready: %s\.local serving HTTP at (\d+) ms since power-on'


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
            # The certificate is for vtr.local: connect to the address, verify that name.
            raw = socket.create_connection((addr, 443), timeout=20)
            c.sock = tls.wrap_socket(raw, server_hostname='vtr.local')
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
    if status != 200 or 'steps 1' not in page or '\n%s:123 ' % HOST_ADDR not in page:
        return 'GET /ntp (%s): %r' % (name, (status, page))
    print('hello_qemu: GET /now 200 %s (%s); /ntp shows the step from %s' %
          (body.strip(), name, HOST_ADDR))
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


def boot_command(image, arch, tmp):
    vars_ = os.path.join(tmp, 'vars.fd')
    shutil.copy(qemu_run.vars_template(arch), vars_)
    img = os.path.join(tmp, 'esp.img')
    shutil.copy(image, img)
    return qemu_run.qemu_command(
        img, vars_, netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
        mac='02:76:74:72:00:03', arch=arch, cpu='host' if arch == 'x86_64' else 'max')


def main():
    image = sys.argv[1]
    arch = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv else 'x86_64'
    tls = None
    if '--https' in sys.argv:
        tls = ssl.create_default_context(cafile=sys.argv[sys.argv.index('--https') + 1])
        tls.minimum_version = ssl.TLSVersion.TLSv1_3
    mdns = sys.argv[sys.argv.index('--mdns') + 1] if '--mdns' in sys.argv else None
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
    guest = subprocess.Popen(boot_command(image, arch, tmp), stdout=out,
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
