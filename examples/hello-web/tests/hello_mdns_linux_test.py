#!/usr/bin/env python3
"""hello-web's Linux process answering for vtr.local (ctest hello_web_mdns_linux): web::mdns
on the Linux host (decision 0108 item 30), in an unprivileged network namespace with its own
mounts. The namespace has a dummy eth0 with ADDR/24 and ADDR6/64 and a default route by it,
so the host finds eth0 from the route (no --interface); avahi-daemon runs there first and
holds port 5353 too (the host shares it by SO_REUSEADDR). In order:

1. the process prints its ready lines by the name, http://vtr.local:8080/ and
   https://vtr.local:8443/ (hello.cpp passes web::https), once the name is served;
2. vtr.local's A record is ADDR and its AAAA records hold ADDR6 (tools/netns's querier,
   asking over IPv4 and over IPv6 on eth0);
3. avahi-resolve agrees on ADDR (skipped, with a line saying so, when avahi-daemon is not
   installed);
4. GET / at the resolved address is the greeting;
5. eth0's IPv4 address moves to MOVED: an unsolicited response for vtr.local with the A
   record MOVED reaches a socket joined to 224.0.0.251 within ANNOUNCED_WITHIN seconds (the
   host reads the change from rtnetlink, the responder probes and announces), and the
   querier then answers MOVED;
6. SIGTERM: the process exits 0, and nothing on stderr says a socket could not be opened or
   a group joined.

usage: hello_mdns_linux_test.py BINARY
"""
import http.client
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

ADDR = '192.168.100.1'
ADDR6 = 'fd00::1'
MOVED = '192.168.100.2'
GATEWAY = '192.168.100.254'
# The probes (three, 250 ms apart, after up to 250 ms) and the first announcement take about
# a second (RFC 6762 8.1, 8.3); the bound leaves room for a loaded machine.
ANNOUNCED_WITHIN = 5.0
# The ready lines (platforms/web-host/linux/include/vtr/web_host/host_mdns.hpp's
# mdns_ready_line: change both).
READY = ['serving on http://vtr.local:8080/', 'serving on https://vtr.local:8443/']


def a_records(data, name):
    """The A records' addresses for `name` in DNS response `data`, or [] when it is not a
    response or cannot be read."""
    try:
        _, flags, qd, an, ns, ar = struct.unpack('!HHHHHH', data[:12])
        if not flags & 0x8000:
            return []
        pos = 12

        def read_name(p):
            labels, jumped, end = [], False, None
            for _ in range(64):
                n = data[p]
                if n & 0xc0 == 0xc0:
                    if not jumped:
                        end = p + 2
                    p, jumped = ((n & 0x3f) << 8) | data[p + 1], True
                    continue
                if n == 0:
                    return '.'.join(labels).lower(), (end if jumped else p + 1)
                labels.append(data[p + 1:p + 1 + n].decode('ascii', 'replace'))
                p += 1 + n
            raise ValueError('name loop')
        for _ in range(qd):
            pos = read_name(pos)[1] + 4
        found = []
        for _ in range(an + ns + ar):
            owner, pos = read_name(pos)
            typ, _cls, _ttl, rdlen = struct.unpack('!HHIH', data[pos:pos + 10])
            pos += 10
            if typ == 1 and rdlen == 4 and owner == name:
                found.append(socket.inet_ntoa(data[pos:pos + 4]))
            pos += rdlen
        return found
    except (ValueError, IndexError, struct.error):
        return []


class Listener:
    """A socket on port 5353 joined to 224.0.0.251 on eth0 (shared by SO_REUSEADDR), noting
    when a response first carries vtr.local's A record with a given address."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(('', 5353))
        mreqn = struct.pack('4s4si', socket.inet_aton('224.0.0.251'), b'\0' * 4,
                            socket.if_nametoindex('eth0'))  # struct ip_mreqn
        self.sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreqn)
        self.sock.settimeout(0.2)
        self.wanted, self.seen_at, self.done = None, None, False
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while not self.done:
            try:
                data, _ = self.sock.recvfrom(9000)
            except socket.timeout:
                continue
            except OSError:
                return
            if self.wanted and self.seen_at is None and self.wanted in a_records(
                    data, 'vtr.local'):
                self.seen_at = time.monotonic()

    def stop(self):
        self.done = True
        self.thread.join()
        self.sock.close()


def own_resolv_conf(tmp):
    """An empty /etc/resolv.conf in the namespace's mounts: no name server, so NTP stays
    quiet and nothing leaves for the outside."""
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w'):
        pass
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')


def read_ready(proc):
    """The ready lines the process printed among its first lines, or raises."""
    seen = []
    deadline = time.time() + 15
    while any(w not in seen for w in READY) and time.time() < deadline and len(seen) < 16:
        line = proc.stdout.readline()
        if not line:
            break
        seen.append(line.strip())
    if any(w not in seen for w in READY):
        raise RuntimeError('stdout %r, wanted the lines %r' % (seen, READY))
    print('hello_mdns_linux: ready lines %r' % READY)


def get(host):
    conn = http.client.HTTPConnection(host, 8080, timeout=5)
    try:
        conn.request('GET', '/')
        response = conn.getresponse()
        return response.status, response.read().decode()
    finally:
        conn.close()


def check_names(avahi):
    """Steps 2 to 4: why vtr.local does not resolve as wanted, or None."""
    found = netns.mdns_query('vtr', timeout=2.0)
    if found != ADDR:
        return 'vtr.local A: %r, wanted %s' % (found, ADDR)
    found6 = netns.mdns_query('vtr', timeout=2.0, qtype=28, iface='eth0', every=True) or []
    if ADDR6 not in found6:
        return 'vtr.local AAAA: %r, wanted %s among them' % (found6, ADDR6)
    print('hello_mdns_linux: vtr.local A %s, AAAA %s' % (found, ', '.join(found6)))
    if avahi is None:
        print('hello_mdns_linux: avahi-daemon is not installed: its check is skipped')
    else:
        resolved = avahi.resolve('vtr', time.time() + 10)
        if resolved != ADDR:
            return 'avahi-resolve vtr.local: %r, wanted %s' % (resolved, ADDR)
        print('hello_mdns_linux: avahi-resolve agrees, %s' % resolved)
    status, body = get(found)
    if status != 200 or body != 'Hello from vtr!\n':
        return 'GET / at %s: %d %r' % (found, status, body)
    print('hello_mdns_linux: GET / at %s 200' % found)
    return None


def check_move(listener):
    """Step 5: why the moved address is not announced promptly, or None."""
    listener.wanted = MOVED
    moved_at = time.monotonic()
    netns.sh('ip', 'addr', 'del', ADDR + '/24', 'dev', 'eth0')
    netns.sh('ip', 'addr', 'add', MOVED + '/24', 'dev', 'eth0')
    netns.sh('ip', 'route', 'add', 'default', 'via', GATEWAY, 'dev', 'eth0')
    netns.sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', 'eth0')
    while listener.seen_at is None and time.monotonic() - moved_at < ANNOUNCED_WITHIN:
        time.sleep(0.05)
    if listener.seen_at is None:
        return 'no announcement of %s within %.1f s of the move' % (MOVED, ANNOUNCED_WITHIN)
    found = netns.mdns_query('vtr', timeout=2.0)
    if found != MOVED:
        return 'vtr.local A after the move: %r, wanted %s' % (found, MOVED)
    print('hello_mdns_linux: %s announced %.2f s after the move' %
          (MOVED, listener.seen_at - moved_at))
    return None


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns(mount=True)
    netns.setup_dummy('eth0', ADDR + '/24')
    netns.sh('ip', '-6', 'addr', 'add', ADDR6 + '/64', 'dev', 'eth0', 'nodad')
    netns.sh('ip', 'route', 'add', 'default', 'via', GATEWAY, 'dev', 'eth0')
    tmp = tempfile.mkdtemp(prefix='vtr-hello-mdns-')
    own_resolv_conf(tmp)
    avahi = netns.Avahi('eth0') if shutil.which('avahi-daemon') else None
    proc = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443'],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    listener = None
    problem = None
    try:
        read_ready(proc)
        listener = Listener()
        problem = check_names(avahi) or check_move(listener)
        if not problem:
            proc.send_signal(signal.SIGTERM)
            code = proc.wait(timeout=10)
            # The move takes the default route away for a moment, so a notice that the name
            # waits for an interface may follow it: not an error.
            errors = [line for line in proc.stderr.read().splitlines() if 'cannot' in line]
            if code != 0:
                problem = 'exit status %d after SIGTERM, wanted 0' % code
            elif errors:
                problem = 'stderr: %r' % errors
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
        problem = str(e)
    finally:
        if listener:
            listener.stop()
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        if avahi:
            avahi.stop()
    if problem:
        if proc.stderr and not proc.stderr.closed:
            sys.stdout.write(proc.stderr.read()[-2000:])
        sys.exit('hello_mdns_linux FAILED: ' + problem)
    print('hello_mdns_linux ok')


if __name__ == '__main__':
    main()
