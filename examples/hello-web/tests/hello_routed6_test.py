#!/usr/bin/env python3
"""hello-web's Linux process over a routed IPv6 address (ctest hello_web_linux_routed6):
two network namespaces in an unprivileged user namespace, a router and the server, joined
by a veth pair. The router advertises LINK_PREFIX on its end (dnsmasq's RAs, SLAAC only:
RFC 4861, 4862) and forwards; its DNS server (dnsmasq) and NTP server (chronyd serving
its local clock, ntp_peer.py) sit on SERVICES, another prefix, which the server reaches
only through the default route the RA gave it. The server's /etc/resolv.conf (bind-mounted
in the shared mounts) names the IPv6 DNS server alone, which answers pool.ntp.org with an
AAAA record and no A record. So, with web::ipv6 (decision 0108 item 33), in order:

1. the server's kernel forms a SLAAC address on LINK_PREFIX and a default route;
2. the process prints its serving line; GET / from the router to the SLAAC address over
   HTTP is the greeting;
3. the event log (stderr) shows the pool's name resolved over IPv6 to NTP_ADDR, the
   source added, and the clock stepped: NTP over IPv6 through the router; GET /now is 200.

usage: hello_routed6_test.py BINARY
"""
import os
import re
import subprocess
import sys
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import log_lines  # noqa: E402
import netns  # noqa: E402
import ntp_peer  # noqa: E402
import run_dir  # noqa: E402

LINK_PREFIX = 'fd00:76:75::'      # the veth link's /64, advertised by the router
ROUTER_ADDR = 'fd00:76:75::1'     # the router's address on it
DNS_ADDR = 'fd00:76:77::53'       # the services' prefix, off the link: routed
NTP_ADDR = 'fd00:76:77::123'
PORT = 8080
# The event log's lines (log's console format, plain on a pipe, undecorated: log_lines.py)
# that show NTP over IPv6: the AAAA lookup's end, the source, and the clock set from it.
LOG_LINES = [
    r' I dns  AAAA pool\.ntp\.org → ' + re.escape(NTP_ADDR) + ' ' + log_lines.ELAPSED + '$',
    r' I ntp  ' + re.escape(NTP_ADDR) + r' added from the pool$',
    r' I ntp  clock stepped by ',
]


def in_server(pid, *cmd):
    """`cmd` in the server's network namespace (the holder process `pid`'s)."""
    return ['nsenter', '--net=/proc/%d/ns/net' % pid, '--'] + list(cmd)


def slaac_address(pid, deadline):
    """The server's global address on LINK_PREFIX once SLAAC formed it and DAD passed (a
    tentative one is not a source, and the kernel would send from the link-local address,
    which chronyd does not serve), with a default route; or None at `deadline`."""
    while time.monotonic() < deadline:
        addrs = subprocess.run(in_server(pid, 'ip', '-6', '-o', 'addr', 'show', 'dev', 'h0',
                                         'scope', 'global', '-tentative'),
                               capture_output=True, text=True).stdout
        routes = subprocess.run(in_server(pid, 'ip', '-6', 'route', 'show', 'default'),
                                capture_output=True, text=True).stdout
        found = re.search(r'inet6 (' + re.escape(LINK_PREFIX[:-1]) + r'[0-9a-f:]+)/64', addrs)
        if found and 'via fe80::' in routes:
            return found.group(1)
        time.sleep(0.2)
    return None


def get(addr, path):
    """GET `path` from the server at `addr` (IPv6): (status, body)."""
    try:
        with urllib.request.urlopen('http://[%s]:%d%s' % (addr, PORT, path), timeout=5) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode()


def own_resolver(tmp):
    """dnsmasq on DNS_ADDR answering pool.ntp.org with NTP_ADDR's AAAA record (no A), and
    /etc/resolv.conf naming DNS_ADDR alone; with the RAs for SLAAC on r0."""
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w') as f:
        f.write('nameserver %s\n' % DNS_ADDR)
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')
    env = dict(os.environ, LD_PRELOAD=netns._shim(tmp))  # pylint: disable=protected-access
    log = os.path.join(tmp, 'dnsmasq.log')
    proc = subprocess.Popen(
        ['dnsmasq', '--user=root', '--group=root', '--port=53', '--conf-file=/dev/null',
         '--interface=r0', '--interface=lo', '--bind-dynamic', '--keep-in-foreground',
         '--no-resolv', '--no-hosts', '--address=/pool.ntp.org/' + NTP_ADDR,
         '--enable-ra', '--dhcp-range=::,constructor:r0,ra-only,64,10m', '--log-queries',
         '--log-facility=' + log, '--pid-file=' + os.path.join(tmp, 'pid')], env=env)
    time.sleep(0.3)
    if proc.poll() is not None:
        raise RuntimeError('dnsmasq failed to start: ' + open(log).read())
    return proc, log


def main():
    binary = sys.argv[1]
    if not ntp_peer.available():
        print('SKIP: chronyd not installed')
        sys.exit(77)
    netns.reexec_in_netns(mount=True)
    started = time.monotonic()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    ntp_peer.own_run_chrony()
    tmp = run_dir.make('hello-routed6')
    # The server's namespace, held by a process of its own; its end of the link moved in.
    holder = subprocess.Popen(['unshare', '--net', 'sleep', '600'])
    procs = [holder]
    problem = None
    proc = peer = dns_log = None
    try:
        time.sleep(0.1)
        netns.sh('ip', 'link', 'add', 'r0', 'type', 'veth', 'peer', 'name', 'h0')
        netns.sh('ip', 'link', 'set', 'h0', 'netns', str(holder.pid))
        with open('/proc/sys/net/ipv6/conf/all/forwarding', 'w') as f:
            f.write('1')
        netns.sh('ip', '-6', 'addr', 'add', ROUTER_ADDR + '/64', 'dev', 'r0', 'nodad')
        for addr in (DNS_ADDR, NTP_ADDR):
            netns.sh('ip', '-6', 'addr', 'add', addr + '/128', 'dev', 'lo')
        netns.sh('ip', 'link', 'set', 'r0', 'up')
        subprocess.run(in_server(holder.pid, 'ip', 'link', 'set', 'lo', 'up'), check=True)
        subprocess.run(in_server(holder.pid, 'ip', 'link', 'set', 'h0', 'up'), check=True)
        dns, dns_log = own_resolver(tmp)
        procs.append(dns)
        peer = ntp_peer.Chronyd('127.0.0.1', '127.0.0.1', NTP_ADDR, LINK_PREFIX + '/64')
        addr = slaac_address(holder.pid, time.monotonic() + 15)
        if addr is None:
            raise RuntimeError('no SLAAC address and default route on h0')
        print('hello_routed6: SLAAC address %s, %.1f s' % (addr, time.monotonic() - started))
        proc = subprocess.Popen(in_server(holder.pid, binary, '--port', str(PORT)),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = proc.stdout.readline().strip()
        if line != 'serving on http://127.0.0.1:%d/' % PORT:
            raise RuntimeError('serving line %r' % line)
        got = get(addr, '/')
        if got != (200, 'Hello from vtr!\n'):
            raise RuntimeError('GET / over IPv6: %r' % (got,))
        print('hello_routed6: GET / 200 from the router to %s' % addr)
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline and get(addr, '/now')[0] != 200:
            time.sleep(0.3)
        status = get(addr, '/now')[0]
        if status != 200:
            raise RuntimeError('GET /now: %d after 20 s, wanted 200 (the NTP clock set)' % status)
        print('hello_routed6: GET /now 200, %.1f s' % (time.monotonic() - started))
        proc.terminate()
        proc.wait(timeout=10)
        lines = log_lines.undecorated(proc.stderr.read()).splitlines()
        for want in LOG_LINES:
            if not any(re.search(want, text) for text in lines):
                raise RuntimeError('no log line matching %r in %r' % (want, lines[-20:]))
        asked = open(dns_log).read()
        if 'query[AAAA] pool.ntp.org from ' + LINK_PREFIX[:-1] not in asked:
            raise RuntimeError('no AAAA query from the server\'s SLAAC prefix in dnsmasq\'s log')
        print('hello_routed6: NTP over IPv6 through the router: %s' % NTP_ADDR)
    except (RuntimeError, subprocess.SubprocessError, OSError) as e:
        problem = str(e)
    finally:
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()
        if peer is not None:
            peer.stop()
        for p in procs:
            if p.poll() is None:
                p.terminate()
                p.wait()
    if problem:
        if proc is not None:
            # The event log but the request lines (the /now polls).
            lines = [text for text in proc.stderr.read().splitlines() if ' http ' not in text]
            sys.stdout.write('stderr:\n' + '\n'.join(lines[-15:]) + '\n')
        if dns_log is not None and os.path.exists(dns_log):
            sys.stdout.write(open(dns_log).read()[-1500:])
        sys.exit('hello_routed6 FAILED: ' + problem)
    print('hello_routed6 ok: %.1f s' % (time.monotonic() - started))


if __name__ == '__main__':
    main()
