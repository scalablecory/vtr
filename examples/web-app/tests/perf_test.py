#!/usr/bin/env python3
"""End-to-end performance of the M1 compositions, with the Linux kernel stack as the
reference (M1b performance item 2).

usage: perf_test.py [--sockets BIN] [--tap BIN] [--image IMG] [--seconds 10] [--repeat 3]
                    [--only linux-tap,uefi]
For a before/after comparison of a change use tools/perf/ab.py, which runs this and
prints one table of differences.

Each composition runs in its own unprivileged network namespace, driven by Linux clients:
  - linux-sockets (the reference): the app on io_uring kernel sockets, on a dummy
    interface; clients reach it through the kernel's local path.
  - linux-tap: the native stack on a TAP device, DHCP from dnsmasq.
  - uefi: the bootable image under QEMU/KVM with virtio-net on a TAP (no vhost).
Measured for each: time to ready (start to the first HTTP 200; for the image also the
firmware's share and its own ready time), wrk requests per second and latency at 1, 8 and
24 keep-alive connections (below the app's cap of 32 concurrent connections), and chargen
(download) and discard (upload) throughput. Each measurement runs `repeat` times and the
best run is kept, since the development machine is shared.
Prints a markdown table; the numbers and the machine go in examples/web-app/README.md
and the M1b performance targets record.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
import interop_test  # noqa: E402
import m1_test  # noqa: E402

NAME = 'vtr'
HOST = '192.168.100.1'


def wrk(addr, connections, seconds):
    r = subprocess.run(['wrk', '-t%d' % min(2, connections), '-c%d' % connections,
                        '-d%ds' % seconds, '--latency', '--timeout', '5s',
                        'http://%s/' % addr], capture_output=True, text=True)
    out = r.stdout
    if r.returncode != 0 or 'Non-2xx' in out or 'Socket errors' in out:
        try:  # the app's counters say why (resets, SYN drops, pool exhaustion)
            with urllib.request.urlopen('http://%s/stats' % addr, timeout=2) as s:
                stats = s.read().decode()
        except OSError as e:
            stats = '(no /stats: %s)' % e
        raise RuntimeError('wrk -c%d: %s %s\n/stats:\n%s' % (connections, out, r.stderr, stats))
    rps = float(re.search(r'Requests/sec:\s+([\d.]+)', out).group(1))
    pct = dict(re.findall(r'\s+(50|99)%\s+(\S+)', out))
    return {'rps': rps, 'p50': pct.get('50', '?'), 'p99': pct.get('99', '?')}


def http_ok(addr):
    try:
        with urllib.request.urlopen('http://%s/' % addr, timeout=1) as r:
            return r.status == 200
    except OSError:
        return False


def one(kind, target, seconds, repeat):
    """Runs inside the namespace: measures one composition, prints JSON."""
    native = kind != 'linux-sockets'
    out = tempfile.TemporaryFile(mode='w+')
    if native:
        netns.setup_tap('tap0', HOST + '/24')
        dns = netns.Dnsmasq('tap0', lease='1h')
    else:
        netns.setup_dummy('eth0', HOST + '/24')
        dns = None
    t0 = time.time()
    app, _ = interop_test.start(kind, target, out)
    res = {'kind': kind}
    try:
        addr = HOST if not native else netns.resolve(NAME, time.time() + 120, cross_check=False)
        while not http_ok(addr):
            if time.time() - t0 > 120:
                raise RuntimeError('no HTTP 200 within 120 s')
            time.sleep(0.01)
        res['ready_s'] = time.time() - t0
        wrk(addr, 16, 2)  # warm up
        for c in (1, 8, 24):
            runs = [wrk(addr, c, seconds) for _ in range(repeat)]
            res['wrk%d' % c] = max(runs, key=lambda r: r['rps'])
        size = 64 << 20
        res['chargen_mbs'] = max(interop_test.chargen(addr, size, timeout=300)
                                 for _ in range(repeat))
        res['discard_mbs'] = max(interop_test.discard(addr, size, timeout=300)
                                 for _ in range(repeat))
        # After the heaviest load: every coroutine frame still came from its size class,
        # so the first-fit heap (O(n) free) was never on the request path.
        m1_test.check_frames(kind, addr)
        if kind == 'uefi':  # the image's own account (its ready line follows mDNS probing)
            out.seek(0)
            log = out.read()
            m = re.search(r'ready: .* at (\d+) ms since power-on', log)
            f = re.search(r'boot: firmware ([\d.]+) ms', log)
            res['image_ready_ms'] = int(m.group(1)) if m else None
            res['firmware_ms'] = float(f.group(1)) if f else None
    finally:
        app.terminate()
        try:
            app.wait(10)
        except subprocess.TimeoutExpired:
            app.kill()
        if dns:
            dns.stop()
    print('RESULT ' + json.dumps(res))


def table(results):
    rows = [
        ('Ready (start to first HTTP 200)', lambda r: '%.2f s' % r['ready_s']),
        ('  image: firmware, then ready (mDNS announced)',
         lambda r: '%.2f s, %.2f s' % (r['firmware_ms'] / 1000, r['image_ready_ms'] / 1000)
         if r.get('firmware_ms') and r.get('image_ready_ms') else ''),
        ('wrk, 1 connection: req/s', lambda r: '%.0f' % r['wrk1']['rps']),
        ('  p50 / p99', lambda r: '%s / %s' % (r['wrk1']['p50'], r['wrk1']['p99'])),
        ('wrk, 8 connections: req/s', lambda r: '%.0f' % r['wrk8']['rps']),
        ('  p50 / p99', lambda r: '%s / %s' % (r['wrk8']['p50'], r['wrk8']['p99'])),
        ('wrk, 24 connections: req/s', lambda r: '%.0f' % r['wrk24']['rps']),
        ('  p50 / p99', lambda r: '%s / %s' % (r['wrk24']['p50'], r['wrk24']['p99'])),
        ('chargen download, 64 MiB', lambda r: '%.1f MB/s' % r['chargen_mbs']),
        ('discard upload, 64 MiB', lambda r: '%.1f MB/s' % r['discard_mbs']),
    ]
    names = {'linux-sockets': 'Linux kernel stack (sockets)', 'linux-tap': 'native stack on TAP',
             'uefi': 'bootable image (QEMU/KVM, virtio)'}
    lines = ['| Measure | ' + ' | '.join(names[r['kind']] for r in results) + ' |',
             '|---|' + '---|' * len(results)]
    for title, f in rows:
        lines.append('| %s | %s |' % (title, ' | '.join(f(r) for r in results)))
    return '\n'.join(lines)


def main():
    if len(sys.argv) > 1 and sys.argv[1] == '--one':
        netns.reexec_in_netns()
        one(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]))
        return
    ap = argparse.ArgumentParser()
    b = os.path.join(ROOT, 'build')
    ap.add_argument('--sockets', default=os.path.join(b, 'linux-clang/vtr/web-app/web_app_linux'))
    # The test builds: the measurements use chargen, discard and /stats.
    ap.add_argument('--tap', default=os.path.join(b, 'linux-clang/vtr/web-app/web_app_tap_test'))
    ap.add_argument('--image', default=os.path.join(b, 'kvm-x86_64/vtr/web-app/web_app_uefi_test.img'))
    ap.add_argument('--seconds', type=int, default=10)
    ap.add_argument('--repeat', type=int, default=3)
    ap.add_argument('--only', help='comma-separated compositions: linux-sockets,linux-tap,uefi')
    a = ap.parse_args()
    only = a.only.split(',') if a.only else None
    results = []
    for kind, target in (('linux-sockets', a.sockets), ('linux-tap', a.tap),
                         ('uefi', a.image)):
        if only and kind not in only:
            continue
        r = subprocess.run([sys.executable, __file__, '--one', kind, os.path.abspath(target),
                            str(a.seconds), str(a.repeat)], capture_output=True, text=True)
        got = [l for l in r.stdout.splitlines() if l.startswith('RESULT ')]
        if r.returncode != 0 or not got:
            sys.exit('%s failed:\n%s\n%s' % (kind, r.stdout[-3000:], r.stderr[-3000:]))
        results.append(json.loads(got[0][7:]))
        print('%s done' % kind, file=sys.stderr)
    cpu = next((l.split(':', 1)[1].strip() for l in open('/proc/cpuinfo')
                if l.startswith('model name')), '?')
    print('%s, %s, load average %.1f; best of %d runs of %d s each.\n'
          % (time.strftime('%Y-%m-%d'), cpu, os.getloadavg()[0], a.repeat, a.seconds))
    print(table(results))
    print('\n```json\n%s\n```' % json.dumps(results, indent=1))


if __name__ == '__main__':
    main()
