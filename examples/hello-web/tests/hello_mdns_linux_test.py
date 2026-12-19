#!/usr/bin/env python3
"""hello-web's Linux process answering for vtr.local (ctest hello_web_mdns_linux): web::mdns
on the Linux host (decision 0108 item 30), in an unprivileged network namespace with its own
mounts. The namespace has a dummy eth0 with ADDR/24 and ADDR6/64 and a default route by it,
so the host finds eth0 from the route (no --interface), and TENTATIVE6, an address whose
DAD (on for eth0, DAD_TRANSMITS probes a second apart) has not finished while the test runs;
avahi-daemon runs there first and holds port 5353 too (the host shares it by SO_REUSEADDR).
In order:

1. the process prints its ready lines by the name, http://vtr.local:8080/ and
   https://vtr.local:8443/ (hello.cpp passes web::https), once the name is served;
2. vtr.local's A record is ADDR and its AAAA records hold ADDR6, and neither TENTATIVE6
   nor lo's ::1 (tools/netns's querier, asking over IPv4 and over IPv6 on eth0);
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
   then answers MOVED; every response that socket saw came with IP TTL 255;
7. SIGTERM: the process exits 0, nothing on stderr says a socket could not be opened or
   a group joined, and stdout has no ready line after those of step 1 (the move's probes
   named the same name).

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
import ssl
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import mdns_rival  # noqa: E402
import netns  # noqa: E402
import tcp_control  # noqa: E402

ADDR = '192.168.100.1'
ADDR6 = 'fd00::1'
TENTATIVE6 = 'fd00::99'
DAD_TRANSMITS = 60
MOVED = '192.168.100.2'
GATEWAY = '192.168.100.254'
RIVAL = '192.168.100.3'  # --conflict's rival responder sends from it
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
    tmp = tempfile.mkdtemp(prefix='vtr-hello-mdns-')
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


def check_names(avahi):
    """Steps 2 to 5: why vtr.local does not resolve as wanted, or None."""
    found = netns.mdns_query('vtr', timeout=2.0)
    if found != ADDR:
        return 'vtr.local A: %r, wanted %s' % (found, ADDR)
    found6 = netns.mdns_query('vtr', timeout=2.0, qtype=28, iface='eth0', every=True) or []
    if ADDR6 not in found6 or TENTATIVE6 in found6 or '::1' in found6:
        return 'vtr.local AAAA: %r, wanted %s and not %s or lo\'s ::1' % (found6, ADDR6,
                                                                         TENTATIVE6)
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
            tmp = tempfile.mkdtemp(prefix='vtr-hello-mdns-conflict-')
            problem = mdns_rival.check_renamed(
                'vtr', ADDR, 8443, lambda: '\n'.join(seen), tmp, rival, ADDR6,
                lambda s: print('hello_mdns_linux: ' + s))
        else:
            listener = netns.MdnsListener('eth0', 'vtr')
            problem = check_names(avahi) or check_move(listener)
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
            again = [line for line in proc.stdout.read().splitlines() if 'serving on' in line]
            if code != 0:
                problem = 'exit status %d after SIGTERM, wanted 0' % code
            elif errors:
                problem = 'stderr: %r' % errors
            elif again:
                problem = 'ready lines after the first by that name: %r' % again
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
        problem = str(e) + (' [%s]' % e.vtr_tcp if hasattr(e, 'vtr_tcp') else '')
    finally:
        capture.stop()
        if listener:
            listener.stop()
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
