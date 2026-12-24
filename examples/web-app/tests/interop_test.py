#!/usr/bin/env python3
"""Interoperability and impairment test for one composition.

usage: interop_test.py linux-sockets|linux-tap|uefi <binary or image>
       [--netem|--netem-only 1|2]

In an unprivileged user, network and mount namespace, against implementations other than
the ones the M1 test uses:
  - DHCP from BusyBox udhcpd (native compositions), with a 30 s lease so the app renews
    during the test;
  - mDNS resolution by Avahi (avahi-daemon on a private D-Bus, avahi-resolve);
  - HTTP load from wrk (keep-alive connections), with no errors allowed;
  - the Linux TCP peer with SACK, timestamps, ECN and window scaling toggled: a chargen
    download (content checked against RFC 864) and a discard upload in each setting;
  - with --netem (native compositions): tc netem delay, loss, duplication, corruption and
    reordering on the TAP in both directions; under each, name resolution, HTTP requests
    and bulk transfer in both directions must still succeed. --netem-only N runs half N
    of the impairment rows (the first three or the last three) without the wrk load and
    the TCP-option rows, so that each part is its own ctest test, under a minute (the
    test tiers' rule).
Throughput and request rates are printed for the record; the pass criteria are about
correctness, not speed.
"""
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
import netns  # noqa: E402
import qemu_run  # noqa: E402
import run_dir  # noqa: E402

# --arch aarch64 (uefi): the AArch64 image on QEMU's virt machine (TCG, AAVMF).
ARCH = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv[3:] else 'x86_64'

HOST_ADDR = '192.168.100.1'
NAME = 'vtr'

TCP_ROWS = [
    ('Linux defaults (SACK, timestamps, window scaling)', dict()),
    ('everything off', dict(sack=False, timestamps=False, window_scaling=False)),
    ('ECN requested', dict(ecn=True)),
    ('timestamps only', dict(sack=False, window_scaling=False)),
    ('SACK only', dict(timestamps=False, window_scaling=False)),
]

NETEM_ROWS = [
    'delay 20ms 5ms',
    'loss 2%',
    'duplicate 2%',
    'corrupt 1%',
    'delay 10ms reorder 25% 50%',
    'delay 15ms 5ms loss 1% duplicate 1% corrupt 0.5%',
]


def chargen_period():
    """One period of the RFC 864 stream: 95 lines of 72 characters and CR LF."""
    out = bytearray()
    for line in range(95):
        out += bytes(32 + (line + c) % 95 for c in range(72)) + b'\r\n'
    return bytes(out)


PERIOD = chargen_period()


def chargen(addr, nbytes, timeout=60):
    """Reads `nbytes` from the chargen service and checks them; returns MB/s."""
    s = socket.create_connection((addr, 19), timeout=timeout)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    got = bytearray()
    t0 = time.time()
    while len(got) < nbytes:
        b = s.recv(min(1 << 16, nbytes - len(got)))
        if not b:
            raise RuntimeError('chargen closed after %d bytes' % len(got))
        got += b
    dt = time.time() - t0
    s.close()
    reps = len(got) // len(PERIOD) + 1
    if bytes(got) != (PERIOD * reps)[:len(got)]:
        first = next(i for i in range(len(got)) if got[i] != PERIOD[i % len(PERIOD)])
        raise RuntimeError('chargen stream wrong at byte %d' % first)
    return nbytes / dt / 1e6


def discard(addr, nbytes, timeout=60):
    """Sends `nbytes` to the discard service, then shuts down and waits for the server's
    close (it reads everything first); returns MB/s."""
    s = socket.create_connection((addr, 9), timeout=timeout)
    chunk = bytes(range(256)) * 256
    t0 = time.time()
    sent = 0
    while sent < nbytes:
        n = min(len(chunk), nbytes - sent)
        s.sendall(chunk[:n])
        sent += n
    s.shutdown(socket.SHUT_WR)
    if s.recv(1) != b'':
        raise RuntimeError('discard sent data')
    dt = time.time() - t0
    s.close()
    return nbytes / dt / 1e6


def curl(url, timeout=15):
    r = subprocess.run(['curl', '-sS', '--max-time', str(timeout), url], capture_output=True,
                       text=True)
    if r.returncode != 0 or 'Hello from vtr!' not in r.stdout:
        raise RuntimeError('curl %s: %s %r' % (url, r.stderr.strip(), r.stdout[:80]))


def wrk(addr, connections=16, seconds=5):
    r = subprocess.run(['wrk', '-t2', '-c%d' % connections, '-d%ds' % seconds, '--latency',
                        '--timeout', '5s', 'http://%s/' % addr], capture_output=True, text=True)
    out = r.stdout
    if r.returncode != 0:
        raise RuntimeError('wrk failed: %s %s' % (out, r.stderr))
    if 'Non-2xx' in out or 'Socket errors' in out:
        raise RuntimeError('wrk saw errors:\n' + out)
    rps = float(re.search(r'Requests/sec:\s+([\d.]+)', out).group(1))
    pct = dict(re.findall(r'\s+(50|99)%\s+(\S+)', out))
    total = int(re.search(r'(\d+) requests in', out).group(1))
    return rps, total, pct.get('50', '?'), pct.get('99', '?')


def start(kind, target, out):
    """Starts the composition; returns (process, QEMU monitor path or None)."""
    if kind == 'linux-sockets':
        return subprocess.Popen([target, '--interface', 'eth0', '--port', '80', '--hostname',
                                 NAME], stdout=out, stderr=subprocess.STDOUT), None
    if kind == 'linux-tap':
        return subprocess.Popen([target, '--interface', 'tap0', '--port', '80', '--hostname',
                                 NAME], stdout=out, stderr=subprocess.STDOUT), None
    tmp = run_dir.make('interop')
    vars_ = os.path.join(tmp, 'vars.fd')
    mon = os.path.join(tmp, 'monitor')
    shutil.copy(qemu_run.vars_template(ARCH), vars_)
    if ARCH == 'aarch64':
        img = os.path.join(tmp, 'esp.img')
        shutil.copy(target, img)
        cmd = qemu_run.qemu_command(img, vars_,
                                    netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
                                    mac='02:76:74:72:00:02', arch='aarch64')
        cmd += ['-monitor', 'unix:%s,server,nowait' % mon]
        return subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT), mon
    cmd = [qemu_run.qemu_binary('qemu-system-x86_64'), '-machine', 'q35,accel=kvm',
           '-cpu', 'host', '-m', '256', '-display', 'none', '-serial', 'stdio', '-no-reboot',
           '-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd',
           '-drive', 'if=pflash,format=raw,file=' + vars_,
           '-drive', 'format=raw,snapshot=on,file=' + target,
           '-netdev', 'tap,id=n0,ifname=tap0,script=no,downscript=no',
           '-device', 'virtio-net-pci,netdev=n0,mac=02:76:74:72:00:02,romfile=',
           '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04',
           '-monitor', 'unix:%s,server,nowait' % mon]
    return subprocess.Popen(cmd, stdout=out, stderr=subprocess.STDOUT), mon


def main():
    kind, target = sys.argv[1], os.path.abspath(sys.argv[2])
    netem_only = '--netem-only' in sys.argv[3:]
    with_netem = netem_only or '--netem' in sys.argv[3:]
    netem_rows = NETEM_ROWS
    if netem_only:
        half = sys.argv[sys.argv.index('--netem-only') + 1]
        if half not in ('1', '2'):
            sys.exit('--netem-only takes 1 or 2')
        middle = len(NETEM_ROWS) // 2
        netem_rows = NETEM_ROWS[:middle] if half == '1' else NETEM_ROWS[middle:]
    netns.reexec_in_netns(mount=True)
    native = kind != 'linux-sockets'
    out = tempfile.TemporaryFile(mode='w+')
    app = dhcpd = avahi = None
    try:
        if native:
            netns.setup_tap('tap0', HOST_ADDR + '/24')
            dhcpd = netns.Udhcpd('tap0', lease_seconds=30)
        else:
            netns.setup_dummy('eth0', HOST_ADDR + '/24')
        avahi = netns.Avahi('tap0' if native else 'eth0')
        app, _mon = start(kind, target, out)
        started = time.time()

        # mDNS: our legacy query (and dig) for the address, then Avahi must agree.
        addr = netns.resolve(NAME, time.time() + 60)
        by_avahi = avahi.resolve(NAME, time.time() + 20)
        if by_avahi != addr:
            raise RuntimeError('avahi-resolve says %s, the legacy query %s' % (by_avahi, addr))
        print('mDNS: avahi-resolve %s.local -> %s (%.1f s after start)'
              % (NAME, by_avahi, time.time() - started))
        # DNS-SD: Avahi browses the HTTP service and resolves its SRV, TXT and address.
        inst, host, sd_addr, sd_port, txt = avahi.browse('_http._tcp', time.time() + 20)
        if (inst, host, sd_addr, sd_port) != (NAME, NAME + '.local', addr, 80) or \
                'path=/' not in txt:
            raise RuntimeError('avahi-browse found %r' % ((inst, host, sd_addr, sd_port, txt),))
        print('DNS-SD: avahi-browse _http._tcp -> "%s" at %s:%d, %s' % (inst, host, sd_port, txt))
        if native:
            if not addr.startswith('192.168.100.'):
                raise RuntimeError('address %s is not from udhcpd' % addr)
            print('DHCP: lease %s from BusyBox udhcpd' % addr)

        # HTTP load with keep-alive connections.
        if not netem_only:
            rps, total, p50, p99 = wrk(addr)
            print('HTTP: wrk 16 connections 5 s: %d requests, %.0f req/s, p50 %s, p99 %s'
                  % (total, rps, p50, p99))

        # The Linux peer's TCP options.
        for title, opts in ([] if netem_only else TCP_ROWS):
            netns.set_tcp_options(**opts)
            down = chargen(addr, 8 << 20)
            up = discard(addr, 8 << 20)
            curl('http://%s/' % addr)
            print('TCP %-50s chargen 8 MiB %7.1f MB/s, discard 8 MiB %7.1f MB/s'
                  % (title + ':', down, up))
        netns.set_tcp_options()
        if kind == 'uefi' and not netem_only:
            # QEMU's virtio-net on a TAP offers HOST_TSO4/6: the chargen data above went
            # out in frames of several segments that the device cut, and arrived intact.
            r = subprocess.run(['curl', '-sS', '--max-time', '5', 'http://%s/stats' % addr],
                               capture_output=True, text=True)
            seg = re.search(r'^virtio\.tx_segmented (\d+)$', r.stdout, re.M)
            tso = re.search(r'^tcp\.tso_frames (\d+)$', r.stdout, re.M)
            if not seg or not tso or int(seg.group(1)) == 0 or \
                    int(seg.group(1)) != int(tso.group(1)):
                raise RuntimeError('segmentation offload unused: %r %r' % (seg and seg.group(0),
                                                                           tso and tso.group(0)))
            print('TSO: %s frames cut by the device' % seg.group(1))

        if with_netem and native:
            for spec in netem_rows:
                netns.netem('tap0', spec)
                t0 = time.time()
                again = netns.resolve(NAME, time.time() + 30, cross_check=False)
                if again != addr:
                    raise RuntimeError('netem %s: resolved %s' % (spec, again))
                for _ in range(10):
                    curl('http://%s/' % addr)
                down = chargen(addr, 2 << 20, timeout=120)
                up = discard(addr, 2 << 20, timeout=120)
                print('netem %-48s ok in %4.1f s; chargen %6.2f MB/s, discard %6.2f MB/s'
                      % (spec + ':', time.time() - t0, down, up))
            netns.netem('tap0', '')

        if native:
            # The 30 s lease was renewed with udhcpd along the way.
            elapsed = time.time() - started
            if elapsed < 20:
                time.sleep(20 - elapsed)
            leased = netns.resolve(NAME, time.time() + 30)
            if leased != addr:
                raise RuntimeError('address changed: %s -> %s' % (addr, leased))
            curl('http://%s/' % addr)
            out.seek(0)
            print('DHCP: still %s after %.0f s with 30 s leases' % (addr, time.time() - started))
        print('interop %s ok' % kind)
    except Exception as e:  # noqa: BLE001
        if app and app.poll() is None:
            app.terminate()
        out.seek(0)
        sys.stderr.write('--- app ---\n%s\n' % out.read()[-6000:])
        if dhcpd:
            sys.stderr.write('--- udhcpd ---\n%s\n' % dhcpd.read_log()[-3000:])
        if avahi:
            sys.stderr.write('--- avahi ---\n%s\n' % avahi.read_log()[-3000:])
        sys.exit('INTEROP FAILED: %s' % e)
    finally:
        if app and app.poll() is None:
            app.terminate()
            try:
                app.wait(5)
            except subprocess.TimeoutExpired:
                app.kill()
        for d in (dhcpd, avahi):
            if d:
                d.stop()


if __name__ == '__main__':
    main()
