#!/usr/bin/env python3
"""M1 acceptance test for one composition.

usage: m1_test.py linux-sockets|linux-tap|uefi <binary or image>

Starts the composition in an unprivileged network namespace, resolves its name with mDNS
(a legacy unicast query to 224.0.0.251:5353, cross-checked with dig), makes two HTTP requests with curl to the
resolved address, and checks that the uptime advances. For linux-tap and uefi the app gets
its address from dnsmasq over DHCP.
"""
import http.client
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

HOST_ADDR = '192.168.100.1'
NAME = 'vtr'


def fail(msg, logs=()):
    for title, text in logs:
        sys.stderr.write('--- %s ---\n%s\n' % (title, text))
    sys.exit('M1 FAILED: ' + msg)


def mdns_query(name, timeout=1.0):
    """One legacy unicast mDNS query (RFC 6762 6.7) from an unconnected socket, so replies
    from the responder's unicast address are accepted (dig connects its socket to the
    group address and so never sees them). Returns the A address or None."""
    qid = 0x5a5a
    q = struct.pack('!HHHHHH', qid, 0, 1, 0, 0, 0)
    for label in (name + '.local').split('.'):
        q += bytes([len(label)]) + label.encode()
    q += b'\x00' + struct.pack('!HH', 1, 1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    try:
        s.sendto(q, ('224.0.0.251', 5353))
        while True:
            data, _ = s.recvfrom(2048)
            rid, flags, qd, an = struct.unpack('!HHHH', data[:8])
            if rid != qid or not flags & 0x8000 or an == 0:
                continue
            pos = 12

            def skip_name(p):
                while True:
                    n = data[p]
                    if n & 0xc0 == 0xc0:
                        return p + 2
                    if n == 0:
                        return p + 1
                    p += 1 + n
            for _ in range(qd):
                pos = skip_name(pos) + 4
            for _ in range(an):
                pos = skip_name(pos)
                typ, _cls, _ttl, rdlen = struct.unpack('!HHIH', data[pos:pos + 10])
                pos += 10
                if typ == 1 and rdlen == 4:
                    return socket.inet_ntoa(data[pos:pos + 4])
                pos += rdlen
    except socket.timeout:
        return None
    finally:
        s.close()


def resolve(name, deadline):
    while time.time() < deadline:
        addr = mdns_query(name)
        if addr:
            # Cross-check with an independent client: dig, unicast to the responder.
            r = subprocess.run(['dig', '+short', '+time=2', '+tries=1', '-p', '5353', '@' + addr,
                                name + '.local'], capture_output=True, text=True)
            if r.stdout.strip() != addr:
                raise RuntimeError('dig @%s disagrees: %r %r' % (addr, r.stdout, r.stderr))
            return addr
        time.sleep(0.2)
    raise RuntimeError('mDNS resolution of %s.local timed out' % name)


def get(url):
    r = subprocess.run(['curl', '-sS', '--max-time', '5', url], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('curl %s: %s' % (url, r.stderr))
    m = re.search(r'uptime_ms: (\d+)', r.stdout)
    if not m or 'Hello from vtr!' not in r.stdout:
        raise RuntimeError('unexpected response: %r' % r.stdout)
    return int(m.group(1)), r.stdout


def main():
    kind, target = sys.argv[1], os.path.abspath(sys.argv[2])
    netns.reexec_in_netns()
    logs = []
    procs = []
    dns = None
    started = time.time()
    try:
        if kind == 'linux-sockets':
            netns.setup_dummy('eth0', HOST_ADDR + '/24')
            out = tempfile.TemporaryFile(mode='w+')
            app = subprocess.Popen([target, '--interface', 'eth0', '--port', '80', '--hostname', NAME],
                                   stdout=out, stderr=subprocess.STDOUT)
            procs.append(('app', app, out))
        else:
            netns.setup_tap('tap0', HOST_ADDR + '/24')
            dns = netns.Dnsmasq('tap0')
            out = tempfile.TemporaryFile(mode='w+')
            if kind == 'linux-tap':
                cmd = [target, '--interface', 'tap0', '--port', '80', '--hostname', NAME]
            else:
                tmp = tempfile.mkdtemp(prefix='vtr-m1-')
                vars_ = os.path.join(tmp, 'vars.fd')
                shutil.copy('/usr/share/OVMF/OVMF_VARS_4M.fd', vars_)
                cmd = ['qemu-system-x86_64', '-machine', 'q35,accel=kvm', '-cpu', 'host', '-m', '256',
                       '-display', 'none', '-serial', 'stdio', '-no-reboot',
                       '-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd',
                       '-drive', 'if=pflash,format=raw,file=' + vars_,
                       '-drive', 'format=raw,file=' + target,
                       '-netdev', 'tap,id=n0,ifname=tap0,script=no,downscript=no',
                       '-device', 'virtio-net-pci,netdev=n0,mac=02:76:74:72:00:02,romfile=',
                       '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
            app = subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT)
            procs.append(('app', app, out))

        deadline = time.time() + 60
        addr = resolve(NAME, deadline)
        t_resolved = time.time() - started
        if kind != 'linux-sockets' and not addr.startswith('192.168.100.'):
            raise RuntimeError('resolved to %s, not a DHCP address' % addr)
        if kind == 'linux-sockets' and addr != HOST_ADDR:
            raise RuntimeError('resolved to %s, expected %s' % (addr, HOST_ADDR))
        up1, body1 = get('http://%s/' % addr)
        time.sleep(1.0)
        up2, body2 = get('http://%s/' % addr)
        if up2 - up1 < 900:
            raise RuntimeError('uptime did not advance: %d then %d' % (up1, up2))
        if 'requests: 2' not in body2:
            raise RuntimeError('request counter wrong: %r' % body2)
        # A second, independent HTTP client (Python's http.client) on one kept-alive
        # connection: two requests, the second a 404.
        c = http.client.HTTPConnection(addr, 80, timeout=5)
        c.request('GET', '/')
        r = c.getresponse()
        if r.status != 200 or b'Hello from vtr!' not in r.read():
            raise RuntimeError('http.client GET / failed: %d' % r.status)
        c.request('GET', '/nope')
        r = c.getresponse()
        r.read()
        if r.status != 404:
            raise RuntimeError('http.client GET /nope: %d' % r.status)
        c.close()
        # ICMP echo and a 404 through the same path.
        if kind != 'linux-sockets':
            subprocess.run(['ping', '-c', '1', '-W', '2', addr], check=True, capture_output=True)
        print(body2, end='')
        print('M1 %s ok: %s.local -> %s, uptime %d -> %d ms, ready (resolved) after %.2f s'
              % (kind, NAME, addr, up1, up2, t_resolved))
    except Exception as e:  # noqa: BLE001
        for title, p, o in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
            o.seek(0)
            logs.append((title, o.read()))
        if dns:
            logs.append(('dnsmasq', dns.read_log()))
        fail(str(e), logs)
    finally:
        for title, p, o in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
        if dns:
            dns.stop()
    for title, p, o in procs:
        o.seek(0)
        sys.stdout.write(o.read())


if __name__ == '__main__':
    main()
