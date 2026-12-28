#!/usr/bin/env python3
"""Soak test of the bootable composition (M1b item 7).

usage: soak_test.py <image> [--hours 24] [--out DIR] [--lease 120]

Boots the image under QEMU/KVM in an unprivileged network namespace with dnsmasq (short
leases, so it renews all along) and keeps it busy:
  - an HTTP request every 100 ms, on new connections and on kept-alive ones;
  - an mDNS query every 10 s, the answer checked against the leased address;
  - a 1 MiB chargen download and a 1 MiB discard upload every 30 s;
  - a wrk burst (16 connections, 10 s) every 2 hours;
  - a 5 s link flap (QEMU monitor) every 3 hours.
Every hour the load pauses for 2 minutes (connections close, TIME-WAIT expires) and the
image's 30 s counter dump is sampled. The image must stay up, every operation outside a
link flap must succeed, and the resource gauges (free buffers in every pool, TCP
connections, HTTP connections being served, live tasks) of the first and the last quiet
sample must be equal. Results go to DIR (default
build/soak/<timestamp>): serial.log, samples.tsv, summary.txt.
"""
import argparse
import datetime
import http.client
import os
import re
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
import interop_test  # noqa: E402  (start(), chargen(), discard())
import m1_test  # noqa: E402  (monitor())

NAME = 'vtr'


class Load:
    def __init__(self, addr, log):
        self.addr = addr
        self.log = log
        self.paused = threading.Event()
        self.stop = threading.Event()
        self.flapping = threading.Event()
        self.lock = threading.Lock()
        self.counts = {}
        self.threads = []

    def count(self, what, ok, detail=''):
        with self.lock:
            k = (what, 'ok' if ok else ('flap' if self.flapping.is_set() else 'fail'))
            self.counts[k] = self.counts.get(k, 0) + 1
        if not ok:
            self.log.write('%s %s failed%s: %s\n' % (datetime.datetime.now().isoformat(
                timespec='seconds'), what, ' (link flap)' if self.flapping.is_set() else '',
                detail))
            self.log.flush()

    def failures(self):
        with self.lock:
            return sum(v for (w, r), v in self.counts.items() if r == 'fail')

    def loop(self, what, every, fn):
        def run():
            while not self.stop.is_set():
                if not self.paused.is_set():
                    try:
                        fn()
                        self.count(what, True)
                    except Exception as e:  # noqa: BLE001
                        self.count(what, False, str(e))
                self.stop.wait(every)
        t = threading.Thread(target=run, daemon=True)
        t.start()
        self.threads.append(t)

    def http_new(self):
        c = http.client.HTTPConnection(self.addr, 80, timeout=10)
        c.request('GET', '/')
        r = c.getresponse()
        body = r.read()
        c.close()
        if r.status != 200 or b'Hello from vtr!' not in body:
            raise RuntimeError('status %d' % r.status)

    def http_kept(self):
        if not hasattr(self, '_kept'):
            self._kept = None
        for attempt in range(2):
            try:
                if self._kept is None:
                    self._kept = http.client.HTTPConnection(self.addr, 80, timeout=10)
                self._kept.request('GET', '/')
                r = self._kept.getresponse()
                body = r.read()
                if r.getheader('Connection', '').lower() == 'close':
                    self._kept.close()
                    self._kept = None
                if r.status != 200 or b'Hello from vtr!' not in body:
                    raise RuntimeError('status %d' % r.status)
                return
            except (OSError, http.client.HTTPException):
                # The server may close an idle kept-alive connection (idle timeout): reopen.
                if self._kept:
                    self._kept.close()
                self._kept = None
                if attempt == 1:
                    raise

    def mdns(self):
        got = netns.mdns_query(NAME, timeout=2.0)
        if got != self.addr:
            raise RuntimeError('resolved %r' % got)

    def bulk(self):
        interop_test.chargen(self.addr, 1 << 20, timeout=60)
        interop_test.discard(self.addr, 1 << 20, timeout=60)

    def wrk(self):
        interop_test.wrk(self.addr, connections=16, seconds=10)


def last_dump(serial_path):
    """The last complete 30 s dump in the serial log ("vtr.dump", telemetry format 2 lines
    "<group>.<name> <value>[ gauge| peak]", "vtr.uptime_ms <ms>"): {name: value}."""
    text = open(serial_path, errors='replace').read()
    end = text.rfind('vtr.uptime_ms ')
    start = text.rfind('vtr.dump\n', 0, end)
    if end < 0 or start < 0:
        return None
    vals = dict(re.findall(r'^([a-z][\w.]*) (\d+)(?: gauge| peak)?$', text[start:end], re.M))
    up = re.match(r'vtr\.uptime_ms (\d+)', text[end:])
    vals['uptime_ms'] = up.group(1) if up else '0'
    return {k: int(v) for k, v in vals.items()}


def is_gauge(name):
    """Resource gauges: equal at quiet points unless something leaks. (Armed timers are
    not among them: DHCP and mDNS arm and disarm theirs on their own schedules.)"""
    return (name.endswith('.available') or
            name in ('tcp.connections', 'http.active', 'exec.live_tasks'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--hours', type=float, default=24)
    ap.add_argument('--out')
    ap.add_argument('--lease', default='2m')
    a = ap.parse_args()
    image = os.path.abspath(a.image)
    out_dir = os.path.abspath(a.out or os.path.join(
        ROOT, 'build', 'soak', datetime.datetime.now().strftime('%Y%m%d-%H%M%S')))
    os.makedirs(out_dir, exist_ok=True)
    netns.reexec_in_netns()
    # Boot a copy: the build may replace the image while a day-long run reads it.
    copy = os.path.join(out_dir, os.path.basename(image))
    if image != copy:
        shutil.copy(image, copy)
        image = copy

    netns.setup_tap('tap0', '192.168.100.1/24')
    dns = netns.Dnsmasq('tap0', lease=a.lease)
    serial_path = os.path.join(out_dir, 'serial.log')
    serial = open(serial_path, 'w+')
    app, mon = interop_test.start('uefi', image, serial)
    events = open(os.path.join(out_dir, 'events.log'), 'w')
    samples = open(os.path.join(out_dir, 'samples.tsv'), 'w')
    summary = open(os.path.join(out_dir, 'summary.txt'), 'w')
    load = None
    started = time.time()
    try:
        addr = netns.resolve(NAME, time.time() + 120)
        events.write('ready: %s after %.1f s\n' % (addr, time.time() - started))
        load = Load(addr, events)
        load.loop('http_new', 0.1, load.http_new)
        load.loop('http_kept', 0.1, load.http_kept)
        load.loop('mdns', 10, load.mdns)
        load.loop('bulk', 30, load.bulk)
        end = started + a.hours * 3600
        next_sample = time.time() + min(600, a.hours * 3600 / 4)  # first after warm-up
        next_wrk = time.time() + 2 * 3600
        next_flap = time.time() + 3 * 3600
        quiet = []
        header = None
        while True:
            now = time.time()
            if app.poll() is not None:
                raise RuntimeError('QEMU exited with %s' % app.returncode)
            if now >= next_wrk:
                next_wrk = now + 2 * 3600
                try:
                    load.wrk()
                    load.count('wrk', True)
                except Exception as e:  # noqa: BLE001
                    load.count('wrk', False, str(e))
            if now >= next_flap:
                next_flap = now + 3 * 3600
                load.flapping.set()
                m1_test.monitor(mon, 'set_link n0 off')
                time.sleep(5)
                m1_test.monitor(mon, 'set_link n0 on')
                time.sleep(15)  # DHCP confirms the lease, mDNS probes and announces again
                load.flapping.clear()
                events.write('%s link flap\n' % datetime.datetime.now().isoformat(
                    timespec='seconds'))
            last = now >= end
            if now >= next_sample or last:
                next_sample = now + 3600
                load.paused.set()
                time.sleep(120)  # idle connections close, TIME-WAIT (60 s) expires
                time.sleep(35)   # a dump taken in the quiet
                d = last_dump(serial_path)
                load.paused.clear()
                if d:
                    d['wall'] = int(time.time())
                    if header is None:
                        header = sorted(d)
                        samples.write('time\t' + '\t'.join(header) + '\n')
                    samples.write(datetime.datetime.now().isoformat(timespec='seconds') + '\t' +
                                  '\t'.join(str(d.get(k, '')) for k in header) + '\n')
                    samples.flush()
                    quiet.append(d)
            if last:
                break
            time.sleep(1)
        load.stop.set()
        for t in load.threads:
            t.join(30)
        gauges = sorted(k for k in quiet[0] if is_gauge(k)) if quiet else []
        first, final = (quiet[0], quiet[-1]) if quiet else ({}, {})
        changed = [(k, first[k], final.get(k)) for k in gauges if first[k] != final.get(k)]
        # Dumps come every 30 s of uptime: a sample whose dump lags the wall clock means
        # the image stopped running its timers (an idle bug found this way once).
        stalled = [(b['wall'] - a_['wall'], (b['uptime_ms'] - a_['uptime_ms']) // 1000)
                   for a_, b in zip(quiet, quiet[1:])
                   if (b['uptime_ms'] - a_['uptime_ms']) / 1000 < b['wall'] - a_['wall'] - 45]
        hours = (time.time() - started) / 3600
        summary.write('soak of %s\n' % image)
        summary.write('ran %.2f h; address %s; %d quiet samples\n' % (hours, addr, len(quiet)))
        for (what, result), n in sorted(load.counts.items()):
            summary.write('  %-10s %-5s %d\n' % (what, result, n))
        for k in ('http.requests', 'dhcp.renewals', 'dhcp.discovers', 'net.rx_frames',
                  'net.tx_frames', 'net.no_buffer', 'tcp.retransmissions', 'tcp.timed_out',
                  'virtio.bad_used', 'exec.stalls', 'uptime_ms'):
            summary.write('  final %s %s\n' % (k, final.get(k)))
        summary.write('gauges first vs last: %s\n' % ('equal' if not changed else changed))
        summary.write('dumps: %s\n' % ('on time' if not stalled else
                                       'stalled (wall s, uptime s): %s' % stalled))
        ok = not changed and not stalled and load.failures() == 0 and quiet
        summary.write('result: %s\n' % ('PASS' if ok else 'FAIL'))
        summary.close()
        sys.stdout.write(open(os.path.join(out_dir, 'summary.txt')).read())
        sys.exit(0 if ok else 1)
    finally:
        if load:
            load.stop.set()
        if app.poll() is None:
            app.terminate()
            try:
                app.wait(10)
            except subprocess.TimeoutExpired:
                app.kill()
        dns.stop()
        events.close()
        samples.close()


if __name__ == '__main__':
    main()
