#!/usr/bin/env python3
"""hello-web's Linux process answering for vtr.local (ctest hello_web_mdns_linux): web::mdns
on the Linux host (decision 0108 item 30), in an unprivileged network namespace with its own
mounts. The namespace has a dummy eth0 with ADDR/24 and ADDR6/64 and a default route by it,
so the host finds eth0 from the route (no --interface), and TENTATIVE6, an address whose
DAD (on for eth0, DAD_TRANSMITS probes a second apart) has not finished while the test runs;
avahi-daemon runs there first and holds port 5353 too (the host shares it by SO_REUSEADDR).
A second dummy, OTHER_IF, holds the route for ff02::fb, so IPv6 multicast reaches eth0 only
when the host sends it by its interface (IPV6_MULTICAST_IF). In order:

1. the process prints its ready lines by the name, http://vtr.local:8080/ and
   https://vtr.local:8443/ (hello.cpp passes web::https), once the name is served;
2. vtr.local's A record is ADDR and its AAAA records hold ADDR6, and not TENTATIVE6, lo's ::1 or
   OTHER_IF's OTHER6 (tools/netns's querier, asking over IPv4 and over IPv6 on eth0); the unicast
   answers to legacy queries (RFC 6762 6.7) over IPv4 and over IPv6 come with IP TTL and hop limit
   255 (RFC 6762 11);
3. dig asking the responder by unicast from ADDR6 (a source on its subnet: RFC 6762 5.5,
   11) gets ADDR6;
4. avahi-resolve agrees on ADDR, and avahi-browse finds _http._tcp on 8080 and
   _https._tcp on 8443 at vtr.local (skipped, with a line saying so, when avahi-daemon is
   not installed);
5. the self-signed leaf on 8443 names vtr.local; GET / at the resolved address is the
   greeting;
6. eth0's IPv4 address moves to MOVED, the default route kept: an unsolicited response for vtr.local
   with the A record MOVED reaches a socket joined to 224.0.0.251 within ANNOUNCED_WITHIN seconds
   (the host reads the change from rtnetlink, the responder probes and announces), and the querier
   then answers MOVED; every response that socket saw came with IP TTL 255; and every IPv6 response
   for vtr.local since the start (a socket on port 5353 joined to ff02::fb on OTHER_IF, hearing
   eth0's through the host's join) arrived by eth0, with hop limit 255, and at least one did;
7. SIGTERM: the process exits 0, nothing on stderr says a socket could not be opened or
   a group joined, and stdout has no ready line after those of step 1 (the move's probes
   named the same name), and one certificate fingerprint, the served leaf's: the leaf
   issued at the start named vtr.local, so the name watch never reissued it.

With --conflict (ctest hello_web_mdns_linux_conflict), after step 1 another responder holds
vtr.local on eth0 (mdns_rival.py, from RIVAL, a second IPv4 address on eth0: the host reads the
first, and its responder drops what comes from its own address), and the default route goes (the
host's notice that the name waits for an interface) and comes back, so the host probes again, meets
the defence and takes vtr-2: it prints fresh ready lines by vtr-2.local, and then it is checked as
hello_web_twin's conflict case is (mdns_rival.check_renamed: the leaf reissued for vtr-2.local,
verified by that name, the old name refused; the host's responder asked by unicast from ADDR6); then
step 7. Steps 2 to 6 are not run.

usage: hello_mdns_linux_test.py BINARY [--conflict]
"""
import http.client
import os
import select
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import mdns_rival  # noqa: E402
import netns  # noqa: E402
import run_dir  # noqa: E402
import self_signed_check  # noqa: E402
import tcp_control  # noqa: E402

ADDR = '192.168.100.1'
ADDR6 = 'fd00::1'
TENTATIVE6 = 'fd00::99'
DAD_TRANSMITS = 60
MOVED = '192.168.100.2'
GATEWAY = '192.168.100.254'
RIVAL = '192.168.100.3'  # --conflict's rival responder sends from it
# A second dummy interface, holding the route for ff02::fb (and no IPv4 multicast route), so
# IPv6 multicast that reaches eth0 left by the interface the host chose.
OTHER_IF = 'eth1'
OTHER6 = 'fd01::1'
# The probes (three, 250 ms apart, after up to 250 ms) and the first announcement take about
# a second (RFC 6762 8.1, 8.3); the bound leaves room for a loaded machine.
ANNOUNCED_WITHIN = 5.0
# The responder serves again (mdns::state::serving) a second after its second announcement,
# about three seconds after a change; step 7's check of no further ready line waits this long
# after the move, so a host printing one at each serving state shows.
SERVING_AGAIN_AFTER = 4.0
# The ready lines by the name answered for (platforms/web-host/linux/include/vtr/web_host/
# host_mdns.hpp's mdns_ready_line: change both).
READY = ['serving on http://%s.local:8080/', 'serving on https://%s.local:8443/']


def setup():
    """eth0 with its addresses and routes, and an empty /etc/resolv.conf in the namespace's
    mounts: no name server, so NTP stays quiet and nothing leaves for the outside."""
    netns.setup_dummy('eth0', ADDR + '/24')
    netns.sh('ip', '-6', 'addr', 'add', ADDR6 + '/64', 'dev', 'eth0', 'nodad')
    netns.sh('ip', 'route', 'add', 'default', 'via', GATEWAY, 'dev', 'eth0')
    # A dummy device does no DAD while it is NOARP, nor with its accept_dad of -1: turn ARP
    # and DAD on to keep TENTATIVE6 tentative.
    netns.sh('ip', 'link', 'set', 'eth0', 'arp', 'on')
    netns.sh('sysctl', '-q', '-w', 'net.ipv6.conf.eth0.accept_dad=1')
    netns.sh('sysctl', '-q', '-w', 'net.ipv6.conf.eth0.dad_transmits=%d' % DAD_TRANSMITS)
    netns.sh('ip', '-6', 'addr', 'add', TENTATIVE6 + '/64', 'dev', 'eth0')
    netns.setup_dummy(OTHER_IF, '192.168.101.1/24', multicast=False)
    netns.sh('ip', '-6', 'addr', 'add', OTHER6 + '/64', 'dev', OTHER_IF, 'nodad')
    # More specific than each interface's ff00::/8 in the local table.
    netns.sh('ip', '-6', 'route', 'add', 'multicast', 'ff02::fb/128', 'dev', OTHER_IF,
             'table', 'local')
    tmp = run_dir.make('hello-mdns')
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w'):
        pass
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')


def read_ready(proc, name):
    """The process's first lines, up to its ready lines by NAME.local, or raises."""
    seen = []
    ready = [line % name for line in READY]
    deadline = time.time() + 15
    while any(w not in seen for w in ready) and time.time() < deadline and len(seen) < 16:
        line = proc.stdout.readline()
        if not line:
            break
        seen.append(line.strip())
    if any(w not in seen for w in ready):
        raise RuntimeError('stdout %r, wanted the lines %r' % (seen, ready))
    print('hello_mdns_linux: ready lines %r' % ready)
    return seen


def read_stderr_until(proc, text, within):
    """The process's stderr up to and including TEXT, read from its descriptor (before
    anything reads it through proc.stderr), or raises after WITHIN seconds."""
    got = b''
    deadline = time.monotonic() + within
    while text.encode() not in got:
        left = deadline - time.monotonic()
        if left <= 0:
            raise RuntimeError('stderr %r, wanted %r' % (got.decode(errors='replace'), text))
        if select.select([proc.stderr.fileno()], [], [], left)[0]:
            chunk = os.read(proc.stderr.fileno(), 4096)
            if not chunk:
                raise RuntimeError('stderr closed before %r: %r' % (text, got))
            got += chunk
    return got.decode(errors='replace')


def rename_after_serving(proc):
    """--conflict: a rival holding vtr.local once the process serves it, and the default
    route taken away (the host's notice that the name waits for an interface) and back, so
    the host probes again on the interface's return (link_changed), meets the defence and
    renames. Returns the rival and the stderr read."""
    netns.sh('ip', 'addr', 'add', RIVAL + '/24', 'dev', 'eth0')
    rival = mdns_rival.Rival('eth0', 'vtr', RIVAL)
    netns.sh('ip', 'route', 'del', 'default')
    notices = read_stderr_until(proc, 'waits for an interface', 10)
    netns.sh('ip', 'route', 'add', 'default', 'via', GATEWAY, 'dev', 'eth0')
    print('hello_mdns_linux: rival up, default route away and back')
    return rival, notices


def get(host):
    conn = http.client.HTTPConnection(host, 8080, timeout=5)
    try:
        conn.request('GET', '/')
        response = conn.getresponse()
        return response.status, response.read().decode()
    finally:
        conn.close()


def dig(server, qtype):
    """vtr.local's records of `qtype` asked of `server` by unicast on port 5353."""
    r = subprocess.run(['dig', '+short', '+time=2', '+tries=1', '-p', '5353', '@' + server,
                        'vtr.local', qtype], capture_output=True, text=True, timeout=10)
    return r.stdout.split()


def query(name, qtype):
    """A DNS query, id 0, for `<name>.local`'s records of `qtype`."""
    q = struct.pack('!HHHHHH', 0, 0, 1, 0, 0, 0)
    for label in (name + '.local').split('.'):
        q += bytes([len(label)]) + label.encode()
    return q + b'\x00' + struct.pack('!HH', qtype, 1)


def unicast_ttl(v6=False):
    """The IP TTL (with `v6`, the hop limit) of the responder's unicast answer to a legacy
    query for vtr.local (RFC 6762 6.7: sent from a port other than 5353 to 224.0.0.251 by
    eth0's multicast route, or with `v6` to ff02::fb on eth0, and answered to the query's
    source at that port), or None when none came within two seconds. Avahi holds no
    vtr.local, so the answer is the host's."""
    s = socket.socket(socket.AF_INET6 if v6 else socket.AF_INET, socket.SOCK_DGRAM)
    if v6:
        level, recv, kind = socket.IPPROTO_IPV6, socket.IPV6_RECVHOPLIMIT, socket.IPV6_HOPLIMIT
        group = ('ff02::fb', 5353, 0, socket.if_nametoindex('eth0'))
    else:  # IP_RECVTTL is 12 on Linux; Python names it only on some platforms
        level, recv, kind = socket.IPPROTO_IP, getattr(socket, 'IP_RECVTTL', 12), socket.IP_TTL
        group = ('224.0.0.251', 5353)
    try:
        s.setsockopt(level, recv, 1)
        s.settimeout(2.0)
        s.sendto(query('vtr', 28 if v6 else 1), group)
        while True:
            data, ancillary, _, _ = s.recvmsg(9000, 64)
            if len(data) < 12 or not data[2] & 0x80 or Mdns6Listener.NAME not in data:
                continue
            for got_level, got_kind, value in ancillary:
                if got_level == level and got_kind == kind:
                    return struct.unpack('i', value[:4])[0]
    except socket.timeout:
        return None
    finally:
        s.close()


class Mdns6Listener:
    """A socket on port 5353 (shared by SO_REUSEADDR) joined to ff02::fb on OTHER_IF alone,
    noting for each response naming vtr.local the interface it arrived by and its hop
    limit. The host's multicast is looped back on the interface it left by (a dummy device
    sends nothing), so a response on eth0 left by eth0, though OTHER_IF holds the route for
    ff02::fb. On eth0 this socket hears the group through the host's own join
    (IPV6_MULTICAST_ALL, on by default): joining there itself would let a host that never
    joins hear the test's queries too."""

    NAME = b'\x03vtr\x05local'

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVPKTINFO, 1)
        self.sock.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVHOPLIMIT, 1)
        self.sock.bind(('::', 5353))
        mreq = socket.inet_pton(socket.AF_INET6, 'ff02::fb') + struct.pack(
            '@I', socket.if_nametoindex(OTHER_IF))  # struct ipv6_mreq
        self.sock.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_JOIN_GROUP, mreq)
        self.sock.settimeout(0.2)
        self.seen = []  # (interface name, hop limit) per response naming vtr.local
        self.done = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.done:
            try:
                data, ancillary, _, _ = self.sock.recvmsg(9000, 128)
            except socket.timeout:
                continue
            except OSError:
                return
            if len(data) < 12 or not data[2] & 0x80 or self.NAME not in data:
                continue
            iface, hops = None, None
            for level, kind, value in ancillary:
                if level == socket.IPPROTO_IPV6 and kind == socket.IPV6_PKTINFO:
                    iface = socket.if_indextoname(struct.unpack('@I', value[16:20])[0])
                elif level == socket.IPPROTO_IPV6 and kind == socket.IPV6_HOPLIMIT:
                    hops = struct.unpack('i', value[:4])[0]
            self.seen.append((iface, hops))

    def stop(self):
        self.done = True
        self.thread.join()
        self.sock.close()


def check_ipv6_multicast(listener6):
    """Why the IPv6 responses did not leave by eth0 with hop limit 255, or None."""
    seen = list(listener6.seen)
    ifaces = {iface for iface, _ in seen}
    if ifaces != {'eth0'}:
        return ('the IPv6 responses for vtr.local arrived by %r, wanted eth0 alone (%s holds '
                'the route for ff02::fb)' % (sorted(ifaces, key=str), OTHER_IF))
    hops = {limit for _, limit in seen}
    if hops != {255}:
        return 'the IPv6 responses came with hop limits %r, wanted 255 alone' % sorted(
            hops, key=str)
    print('hello_mdns_linux: %d IPv6 responses, all by eth0 with hop limit 255' % len(seen))
    return None


def check_names(avahi):
    """Steps 2 to 5: why vtr.local does not resolve as wanted, or None."""
    found = netns.mdns_query('vtr', timeout=2.0)
    if found != ADDR:
        return 'vtr.local A: %r, wanted %s' % (found, ADDR)
    ttl, hops = unicast_ttl(), unicast_ttl(v6=True)
    if (ttl, hops) != (255, 255):
        return ('the unicast answers to legacy queries came with IP TTL %r and hop limit %r, '
                'wanted 255' % (ttl, hops))
    print('hello_mdns_linux: the unicast answers to legacy queries came with IP TTL 255 '
          'and hop limit 255')
    found6 = netns.mdns_query('vtr', timeout=2.0, qtype=28, iface='eth0', every=True) or []
    if ADDR6 not in found6 or {TENTATIVE6, '::1', OTHER6} & set(found6):
        return 'vtr.local AAAA: %r, wanted %s and not %s, lo\'s ::1 or %s\'s %s' % (
            found6, ADDR6, TENTATIVE6, OTHER_IF, OTHER6)
    print('hello_mdns_linux: vtr.local A %s, AAAA %s' % (found, ', '.join(found6)))
    # Over IPv6 only: an IPv4 datagram to ADDR:5353 goes to avahi's IPv4 socket, which the
    # kernel prefers to the host's dual-stack one (services_linux_test.py asks over IPv4).
    unicast6 = dig(ADDR6, 'AAAA')
    if ADDR6 not in unicast6:
        return 'dig by unicast: AAAA %r, wanted %s among them' % (unicast6, ADDR6)
    print('hello_mdns_linux: a unicast query from an on-link IPv6 source answered')
    if avahi is None:
        print('hello_mdns_linux: avahi-daemon is not installed: its check is skipped')
    else:
        resolved = avahi.resolve('vtr', time.time() + 10)
        if resolved != ADDR:
            return 'avahi-resolve vtr.local: %r, wanted %s' % (resolved, ADDR)
        print('hello_mdns_linux: avahi-resolve agrees, %s' % resolved)
        for service, port in (('_http._tcp', 8080), ('_https._tcp', 8443)):
            _, host, address, got, _ = avahi.browse(service, time.time() + 15)
            if (host, address, got) != ('vtr.local', ADDR, port):
                return 'avahi-browse %s: %s %s port %d, wanted vtr.local %s port %d' % (
                    service, host, address, got, ADDR, port)
        print('hello_mdns_linux: avahi-browse finds _http._tcp on 8080, _https._tcp on 8443')
    names = subprocess.run(
        ['openssl', 'x509', '-noout', '-ext', 'subjectAltName'],
        input=ssl.get_server_certificate((ADDR, 8443)), capture_output=True, text=True).stdout
    if 'DNS:vtr.local' not in names:
        return 'the self-signed leaf names %r, wanted DNS:vtr.local among them' % names
    print('hello_mdns_linux: the self-signed leaf names vtr.local')
    status, body = get(found)
    if status != 200 or body != 'Hello from vtr!\n':
        return 'GET / at %s: %d %r' % (found, status, body)
    print('hello_mdns_linux: GET / at %s 200' % found)
    return None


def check_move(listener):
    """Step 6: why the moved address is not announced promptly, or None."""
    # MOVED first, then ADDR away with MOVED promoted in its place: the default route stays,
    # so the host sees an address change on the same running interface (not an interface
    # lost and found, which would probe again by itself).
    netns.sh('sysctl', '-qw', 'net.ipv4.conf.eth0.promote_secondaries=1')
    moved_at = time.monotonic()
    netns.sh('ip', 'addr', 'add', MOVED + '/24', 'dev', 'eth0')
    netns.sh('ip', 'addr', 'del', ADDR + '/24', 'dev', 'eth0')
    routes = subprocess.run(['ip', 'route', 'show', 'default'], capture_output=True, text=True)
    if 'default' not in routes.stdout:
        return 'the default route went with %s' % ADDR
    seen_at = listener.wait_for(MOVED, moved_at, ANNOUNCED_WITHIN)
    if seen_at is None:
        return 'no announcement of %s within %.1f s of the move' % (MOVED, ANNOUNCED_WITHIN)
    found = netns.mdns_query('vtr', timeout=2.0)
    if found != MOVED:
        return 'vtr.local A after the move: %r, wanted %s' % (found, MOVED)
    print('hello_mdns_linux: %s announced %.2f s after the move' % (MOVED, seen_at - moved_at))
    if listener.ttls != {255}:
        return 'the responses came with IP TTL %r, wanted 255 alone' % sorted(listener.ttls)
    print('hello_mdns_linux: every response came with IP TTL 255')
    time.sleep(max(0.0, moved_at + SERVING_AGAIN_AFTER - time.monotonic()))
    return None


def main():
    binary = sys.argv[1]
    conflict = '--conflict' in sys.argv
    netns.reexec_in_netns(mount=True)
    setup()
    avahi = netns.Avahi('eth0') if shutil.which('avahi-daemon') else None
    rival = None
    # From before the start, so the first probes' and announcements' responses count.
    listener6 = None if conflict else Mdns6Listener()
    proc = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443'],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    capture = tcp_control.Capture(8443)
    listener = None
    problem = None
    notices = ''
    try:
        seen = read_ready(proc, 'vtr')
        if conflict:
            rival, notices = rename_after_serving(proc)
            seen += read_ready(proc, 'vtr-2')
            tmp = run_dir.make('hello-mdns-conflict')
            problem = mdns_rival.check_renamed(
                'vtr', ADDR, 8443, lambda: '\n'.join(seen), tmp, rival, ADDR6,
                lambda s: print('hello_mdns_linux: ' + s))
        else:
            listener = netns.MdnsListener('eth0', 'vtr')
            problem = check_names(avahi)
            if not problem:  # the leaf served, before the move takes ADDR away
                served = self_signed_check.fingerprint_of(
                    self_signed_check.served_certificate(ADDR, 8443))
            problem = problem or check_move(listener) or check_ipv6_multicast(listener6)
        if not problem:
            proc.send_signal(signal.SIGTERM)
            code = proc.wait(timeout=10)
            # The move takes the default route away for a moment, so a notice that the name
            # waits for an interface may follow it: not an error.
            errors = [line for line in (notices + proc.stderr.read()).splitlines()
                      if 'cannot' in line]
            # Each probe and announcement after the first named the name served already
            # (the address move; with --conflict, the route's return then vtr-2): no
            # further ready line.
            rest = proc.stdout.read()
            again = [line for line in rest.splitlines() if 'serving on' in line]
            # Without a conflict the leaf is issued once, at the start, naming vtr.local
            # already (the name watch reissues only for a name it does not cover): one
            # fingerprint printed, and it is the leaf served (which names vtr.local).
            printed = self_signed_check.FINGERPRINT.findall('\n'.join(seen) + '\n' + rest)
            if code != 0:
                problem = 'exit status %d after SIGTERM, wanted 0' % code
            elif errors:
                problem = 'stderr: %r' % errors
            elif again:
                problem = 'ready lines after the first by that name: %r' % again
            elif not conflict and printed != [served]:
                problem = 'the leaf\'s fingerprints printed %r, wanted the one served, %s, ' \
                    'alone: the first issue did not name vtr.local' % (printed, served)
            elif not conflict:
                print('hello_mdns_linux: the leaf issued at the start, naming vtr.local, is '
                      'the one served: one fingerprint printed')
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
        problem = str(e) + (' [%s]' % e.vtr_tcp if hasattr(e, 'vtr_tcp') else '')
    finally:
        capture.stop()
        if listener:
            listener.stop()
        if listener6:
            listener6.stop()
        if rival:
            rival.stop()
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        if avahi:
            avahi.stop()
    problem = problem or capture.problem()
    if problem:
        print('--- TCP controls before application cleanup ---\n' + capture.evidence(problem))
        if proc.stderr and not proc.stderr.closed:
            sys.stdout.write(proc.stderr.read()[-2000:])
        sys.exit('hello_mdns_linux FAILED: ' + problem)
    print('hello_mdns_linux ok')


if __name__ == '__main__':
    main()
