"""Helpers for network tests in an unprivileged user+network namespace.

Call reexec_in_netns() first thing in a test script; it re-executes the script under
`unshare -Urn` (root inside the namespace, nothing outside). Then build the topology with
the functions below. See CLAUDE.md for the background.
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def reexec_in_netns():
    if os.environ.get('VTR_IN_NETNS') != '1':
        env = dict(os.environ, VTR_IN_NETNS='1')
        os.execvpe('unshare', ['unshare', '-Urn', sys.executable] + sys.argv, env)


def sh(*cmd):
    subprocess.run(cmd, check=True)


def setup_tap(name='tap0', addr='192.168.100.1/24', multicast=True):
    sh('ip', 'link', 'set', 'lo', 'up')
    sh('ip', 'tuntap', 'add', 'dev', name, 'mode', 'tap')
    sh('ip', 'addr', 'add', addr, 'dev', name)
    sh('ip', 'link', 'set', name, 'up')
    if multicast:
        sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)


def setup_dummy(name='eth0', addr='192.168.100.1/24', multicast=True):
    sh('ip', 'link', 'set', 'lo', 'up')
    sh('ip', 'link', 'add', name, 'type', 'dummy')
    sh('ip', 'addr', 'add', addr, 'dev', name)
    sh('ip', 'link', 'set', name, 'up', 'multicast', 'on')
    if multicast:
        sh('ip', 'route', 'add', '224.0.0.0/4', 'dev', name)


def _shim(tmp):
    so = os.path.join(tmp, 'nosetgroups.so')
    subprocess.run(['cc', '-shared', '-fPIC', '-o', so, os.path.join(HERE, 'nosetgroups.c')],
                   check=True)
    return so


def mdns_query(name, timeout=1.0):
    """One legacy unicast mDNS query (RFC 6762 6.7) for `<name>.local` A, from an
    unconnected socket, so replies from the responder's unicast address are accepted (dig
    connects its socket to the group address and so never sees them). Returns the address
    as a string, or None."""
    qid = 0x5a5a
    q = struct.pack('!HHHHHH', qid, 0, 1, 0, 0, 0)
    for label in (name + '.local').split('.'):
        q += bytes([len(label)]) + label.encode()
    q += b'\x00' + struct.pack('!HH', 1, 1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)

    def skip_name(data, p):
        while True:
            n = data[p]
            if n & 0xc0 == 0xc0:
                return p + 2
            if n == 0:
                return p + 1
            p += 1 + n
    try:
        s.sendto(q, ('224.0.0.251', 5353))
        while True:
            data, _ = s.recvfrom(2048)
            rid, flags, qd, an = struct.unpack('!HHHH', data[:8])
            if rid != qid or not flags & 0x8000 or an == 0:
                continue
            pos = 12
            for _ in range(qd):
                pos = skip_name(data, pos) + 4
            for _ in range(an):
                pos = skip_name(data, pos)
                typ, _cls, _ttl, rdlen = struct.unpack('!HHIH', data[pos:pos + 10])
                pos += 10
                if typ == 1 and rdlen == 4:
                    return socket.inet_ntoa(data[pos:pos + 4])
                pos += rdlen
    except (socket.timeout, OSError):
        return None
    finally:
        s.close()


def resolve(name, deadline, cross_check=True):
    """Polls mDNS until `name.local` resolves or `deadline` (time.time()) passes. With
    cross_check, confirms the answer with dig sent unicast to the responder."""
    while time.time() < deadline:
        addr = mdns_query(name)
        if addr:
            if cross_check:
                r = subprocess.run(['dig', '+short', '+time=2', '+tries=1', '-p', '5353',
                                    '@' + addr, name + '.local'], capture_output=True, text=True)
                if r.stdout.strip() != addr:
                    raise RuntimeError('dig @%s disagrees: %r %r' % (addr, r.stdout, r.stderr))
            return addr
        time.sleep(0.2)
    raise RuntimeError('mDNS resolution of %s.local timed out' % name)


class Dnsmasq:
    """dnsmasq as DHCP server only (no DNS), bound to one interface."""

    def __init__(self, iface='tap0', range_='192.168.100.50,192.168.100.99', lease='2m',
                 extra=()):
        self.tmp = tempfile.mkdtemp(prefix='vtr-dnsmasq-')
        self.log = os.path.join(self.tmp, 'dnsmasq.log')
        env = dict(os.environ, LD_PRELOAD=_shim(self.tmp))
        self.proc = subprocess.Popen(
            ['dnsmasq', '--user=root', '--group=root', '--port=0', '--conf-file=/dev/null',
             '--interface=' + iface, '--bind-interfaces', '--keep-in-foreground',
             '--dhcp-range=%s,%s' % (range_, lease), '--dhcp-authoritative',
             '--pid-file=' + os.path.join(self.tmp, 'pid'),
             '--dhcp-leasefile=' + os.path.join(self.tmp, 'leases'),
             '--log-dhcp', '--log-facility=' + self.log] + list(extra), env=env)
        time.sleep(0.3)
        if self.proc.poll() is not None:
            raise RuntimeError('dnsmasq failed to start: ' + self.read_log())

    def read_log(self):
        try:
            return open(self.log).read()
        except OSError:
            return ''

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait()
