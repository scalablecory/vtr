"""Helpers for network tests in an unprivileged user+network namespace.

Call reexec_in_netns() first thing in a test script; it re-executes the script under
`unshare -Urn` (root inside the namespace, nothing outside). Then build the topology with
the functions below. See design/toolchains.md ("The network namespace lab") for the
background.
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def reexec_in_netns(mount=False):
    """With mount=True the namespace also gets its own mounts, so /run can be replaced
    (Avahi needs that)."""
    if os.environ.get('VTR_IN_NETNS') != '1':
        env = dict(os.environ, VTR_IN_NETNS='1')
        flags = '-Urnm' if mount else '-Urn'
        os.execvpe('unshare', ['unshare', flags, sys.executable] + sys.argv, env)


def sh(*cmd):
    subprocess.run(cmd, check=True)


def setup_tap(name='tap0', addr='192.168.100.1/24', multicast=True, multi_queue=False):
    """multi_queue: a tap QEMU opens several times (-netdev tap,queues=N), one queue per
    virtio-net queue pair."""
    sh('ip', 'link', 'set', 'lo', 'up')
    sh('ip', 'tuntap', 'add', 'dev', name, 'mode', 'tap', *(['multi_queue'] if multi_queue else []))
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


def _shim(tmp, name='nosetgroups'):
    so = os.path.join(tmp, name + '.so')
    subprocess.run(['cc', '-shared', '-fPIC', '-o', so, os.path.join(HERE, name + '.c'), '-ldl'],
                   check=True)
    return so


def mdns_query(name, timeout=1.0, qtype=1, iface=None, every=False):
    """One legacy unicast mDNS query (RFC 6762 6.7) for `<name>.local`'s records of `qtype`
    (1, A; 28, AAAA), from an unconnected socket, so replies from the responder's unicast
    address are accepted (dig connects its socket to the group address and so never sees
    them). Sent to 224.0.0.251, or with `iface` to ff02::fb on that interface. Returns the
    first answer's addresses of that type, as strings, or None; with `every`, the list,
    else the first."""
    qid = 0x5a5a
    q = struct.pack('!HHHHHH', qid, 0, 1, 0, 0, 0)
    for label in (name + '.local').split('.'):
        q += bytes([len(label)]) + label.encode()
    q += b'\x00' + struct.pack('!HH', qtype, 1)
    s = socket.socket(socket.AF_INET6 if iface else socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    group = (('ff02::fb', 5353, 0, socket.if_nametoindex(iface)) if iface else
             ('224.0.0.251', 5353))
    size = 16 if qtype == 28 else 4

    def skip_name(data, p):
        while True:
            n = data[p]
            if n & 0xc0 == 0xc0:
                return p + 2
            if n == 0:
                return p + 1
            p += 1 + n
    try:
        s.sendto(q, group)
        while True:
            data, _ = s.recvfrom(2048)
            rid, flags, qd, an = struct.unpack('!HHHH', data[:8])
            if rid != qid or not flags & 0x8000 or an == 0:
                continue
            pos = 12
            for _ in range(qd):
                pos = skip_name(data, pos) + 4
            found = []
            for _ in range(an):
                pos = skip_name(data, pos)
                typ, _cls, _ttl, rdlen = struct.unpack('!HHIH', data[pos:pos + 10])
                pos += 10
                if typ == qtype and rdlen == size:
                    found.append(socket.inet_ntop(
                        socket.AF_INET6 if size == 16 else socket.AF_INET, data[pos:pos + size]))
                pos += rdlen
            if found:
                return found if every else found[0]
    except (socket.timeout, OSError):
        return None
    finally:
        s.close()


def a_records(data, name):
    """The A records' addresses (strings) owned by `name` (lower case, no trailing dot) in
    every section of DNS response `data`; [] when it is a query or cannot be read."""
    def read_name(p):
        labels, end = [], None
        for _ in range(128):
            n = data[p]
            if n & 0xc0 == 0xc0:
                end = p + 2 if end is None else end
                p = ((n & 0x3f) << 8) | data[p + 1]
                continue
            if n == 0:
                return '.'.join(labels).lower(), (p + 1 if end is None else end)
            labels.append(data[p + 1:p + 1 + n].decode('ascii', 'replace'))
            p += 1 + n
        raise ValueError('a name that loops')
    try:
        _, flags, qd, an, ns, ar = struct.unpack('!HHHHHH', data[:12])
        if not flags & 0x8000:
            return []
        pos = 12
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


class MdnsListener:
    """A socket on port 5353 joined to 224.0.0.251 on interface `iface` (by index, so an
    address change does not matter; the port shared by SO_REUSEADDR), noting when each
    response carrying `<name>.local`'s A record arrives, with its addresses, and the IP TTL
    of each (`ttls`: RFC 6762 11 wants 255)."""

    def __init__(self, iface, name):
        self.name = name + '.local'
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        # IP_RECVTTL (12 on Linux; Python names it only on some platforms).
        self.sock.setsockopt(socket.IPPROTO_IP, getattr(socket, 'IP_RECVTTL', 12), 1)
        self.sock.bind(('', 5353))
        mreqn = struct.pack('4s4si', socket.inet_aton('224.0.0.251'), b'\0' * 4,
                            socket.if_nametoindex(iface))  # struct ip_mreqn
        self.sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreqn)
        self.sock.settimeout(0.2)
        self.seen = []  # (time.monotonic(), [addresses]) per response
        self.ttls = set()
        self.done = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.done:
            try:
                data, ancillary, _, _ = self.sock.recvmsg(9000, 64)
            except socket.timeout:
                continue
            except OSError:
                return
            found = a_records(data, self.name)
            if found:
                self.seen.append((time.monotonic(), found))
                for level, kind, value in ancillary:
                    if level == socket.IPPROTO_IP and kind == socket.IP_TTL:
                        self.ttls.add(struct.unpack('i', value[:4])[0])

    def wait_for(self, address, after, within):
        """The time (time.monotonic()) of the first response after `after` whose A records
        hold `address`, waiting up to `within` seconds past `after`; None if none came."""
        while True:
            for at, found in list(self.seen):
                if at >= after and address in found:
                    return at
            if time.monotonic() - after > within:
                return None
            time.sleep(0.05)

    def wait_for_count(self, address, count, within):
        """True once `count` responses whose A records hold `address` have arrived, waiting
        up to `within` seconds."""
        deadline = time.monotonic() + within
        while sum(1 for _, found in list(self.seen) if address in found) < count:
            if time.monotonic() > deadline:
                return False
            time.sleep(0.05)
        return True

    def stop(self):
        self.done = True
        self.thread.join()
        self.sock.close()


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
    """dnsmasq as DHCP server, bound to one interface; a DNS server too on `dns_port`
    (0, the default: none)."""

    def __init__(self, iface='tap0', range_='192.168.100.50,192.168.100.99', lease='2m',
                 extra=(), dns_port=0):
        self.tmp = tempfile.mkdtemp(prefix='vtr-dnsmasq-')
        self.log = os.path.join(self.tmp, 'dnsmasq.log')
        env = dict(os.environ, LD_PRELOAD=_shim(self.tmp))
        self.proc = subprocess.Popen(
            ['dnsmasq', '--user=root', '--group=root', '--port=%d' % dns_port,
             '--conf-file=/dev/null',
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


class Udhcpd:
    """BusyBox udhcpd as a second DHCP server implementation."""

    def __init__(self, iface='tap0', start='192.168.100.50', end='192.168.100.99',
                 lease_seconds=120, router='192.168.100.1'):
        self.tmp = tempfile.mkdtemp(prefix='vtr-udhcpd-')
        self.leases = os.path.join(self.tmp, 'leases')
        open(self.leases, 'wb').close()
        conf = os.path.join(self.tmp, 'udhcpd.conf')
        with open(conf, 'w') as f:
            f.write('start %s\nend %s\ninterface %s\nlease_file %s\npidfile %s\n'
                    'option subnet 255.255.255.0\noption router %s\noption lease %d\n'
                    'auto_time 1\n' % (start, end, iface, self.leases,
                                        os.path.join(self.tmp, 'pid'), router, lease_seconds))
        self.log = os.path.join(self.tmp, 'udhcpd.log')
        self.out = open(self.log, 'w')
        self.proc = subprocess.Popen(['busybox', 'udhcpd', '-f', conf], stdout=self.out,
                                     stderr=subprocess.STDOUT)
        time.sleep(0.3)
        if self.proc.poll() is not None:
            raise RuntimeError('udhcpd failed to start: ' + self.read_log())

    def read_log(self):
        try:
            return open(self.log).read()
        except OSError:
            return ''

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait()
        self.out.close()


_BUS_CONF = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>system</type>
  <listen>unix:path=/run/dbus/system_bus_socket</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow user="*"/><allow own="*"/><allow send_type="method_call"/>
    <allow send_destination="*"/><allow receive_sender="*"/>
  </policy>
</busconfig>
"""


class Avahi:
    """avahi-daemon as a second mDNS resolver (publishing nothing), on a private system
    D-Bus. Needs reexec_in_netns(mount=True): a tmpfs replaces /run in the namespace."""

    def __init__(self, iface='tap0'):
        self.tmp = tempfile.mkdtemp(prefix='vtr-avahi-')
        sh('mount', '-t', 'tmpfs', 'none', '/run')
        os.makedirs('/run/dbus')
        os.makedirs('/run/avahi-daemon')
        bus = os.path.join(self.tmp, 'bus.conf')
        open(bus, 'w').write(_BUS_CONF)
        conf = os.path.join(self.tmp, 'avahi.conf')
        open(conf, 'w').write('[server]\nuse-ipv4=yes\nuse-ipv6=no\nallow-interfaces=%s\n'
                              'enable-dbus=yes\n[publish]\ndisable-publishing=yes\n' % iface)
        self.log = os.path.join(self.tmp, 'avahi.log')
        self.out = open(self.log, 'w')
        self.bus = subprocess.Popen(['dbus-daemon', '--config-file=' + bus, '--nofork',
                                     '--nopidfile'], stdout=self.out, stderr=subprocess.STDOUT)
        for _ in range(50):
            if os.path.exists('/run/dbus/system_bus_socket'):
                break
            time.sleep(0.05)
        env = dict(os.environ, LD_PRELOAD=_shim(self.tmp, 'avahi_shim'))
        self.proc = subprocess.Popen(['avahi-daemon', '--no-drop-root', '--no-chroot',
                                      '--no-rlimits', '-f', conf], env=env, stdout=self.out,
                                     stderr=subprocess.STDOUT)
        deadline = time.time() + 10
        while time.time() < deadline:
            if 'Server startup complete' in self.read_log():
                return
            if self.proc.poll() is not None:
                break
            time.sleep(0.1)
        raise RuntimeError('avahi-daemon failed to start: ' + self.read_log())

    def resolve(self, name, deadline):
        """`avahi-resolve -4 -n name.local` until it answers or `deadline` passes."""
        while time.time() < deadline:
            r = subprocess.run(['avahi-resolve', '-4', '-n', name + '.local'],
                               capture_output=True, text=True, timeout=10)
            parts = r.stdout.split()
            if r.returncode == 0 and len(parts) == 2:
                return parts[1]
            time.sleep(0.5)
        raise RuntimeError('avahi-resolve %s.local timed out' % name)

    def browse(self, service_type, deadline):
        """`avahi-browse -rpt service_type` until a resolved instance appears or `deadline`
        passes. Returns (instance, host, address, port, txt) of the first IPv4 one."""
        while time.time() < deadline:
            r = subprocess.run(['avahi-browse', '-rpt', service_type], capture_output=True,
                               text=True, timeout=15)
            for line in r.stdout.splitlines():
                f = line.split(';')
                # =;iface;IPv4;instance;type;domain;host;address;port;txt
                if len(f) >= 10 and f[0] == '=' and f[2] == 'IPv4':
                    return f[3], f[6], f[7], int(f[8]), ';'.join(f[9:])
            time.sleep(0.5)
        raise RuntimeError('avahi-browse %s found nothing' % service_type)

    def read_log(self):
        try:
            return open(self.log).read()
        except OSError:
            return ''

    def stop(self):
        for p in (self.proc, self.bus):
            if p.poll() is None:
                p.terminate()
                p.wait()
        self.out.close()


def netem(iface, spec):
    """Impairs both directions of `iface` with `tc netem <spec>` (a string such as
    'delay 20ms 5ms loss 1%'): egress directly, ingress through an ifb device. An empty
    spec removes the impairment."""
    subprocess.run(['tc', 'qdisc', 'del', 'dev', iface, 'root'], capture_output=True)
    subprocess.run(['tc', 'qdisc', 'del', 'dev', iface, 'ingress'], capture_output=True)
    if not spec:
        return
    ifb = 'ifb-' + iface
    if subprocess.run(['ip', 'link', 'show', ifb], capture_output=True).returncode != 0:
        sh('ip', 'link', 'add', ifb, 'type', 'ifb')
        sh('ip', 'link', 'set', ifb, 'up')
    subprocess.run(['tc', 'qdisc', 'del', 'dev', ifb, 'root'], capture_output=True)
    sh('tc', 'qdisc', 'add', 'dev', iface, 'root', 'netem', *spec.split())
    sh('tc', 'qdisc', 'add', 'dev', iface, 'handle', 'ffff:', 'ingress')
    sh('tc', 'filter', 'add', 'dev', iface, 'parent', 'ffff:', 'matchall', 'action', 'mirred',
       'egress', 'redirect', 'dev', ifb)
    sh('tc', 'qdisc', 'add', 'dev', ifb, 'root', 'netem', *spec.split())


def set_tcp_options(sack=True, timestamps=True, ecn=False, window_scaling=True):
    """The Linux peer's TCP options for new connections (per network namespace)."""
    for k, v in (('tcp_sack', sack), ('tcp_timestamps', timestamps), ('tcp_ecn', ecn),
                 ('tcp_window_scaling', window_scaling)):
        with open('/proc/sys/net/ipv4/' + k, 'w') as f:
            f.write('1' if v else '0')
